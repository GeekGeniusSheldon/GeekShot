// The menu's tests, on the fake game (Longshot.exe mod test game/mods/menu; cargo test -p modtool runs them too), its
// settings page hosted as the Insert menu hosts it (game.ui.host) and read from UI's trees (game.ui). The layout tests
// give the menu the rows the system mods declare (game.menu.systemSettings: their manifests, each row placed by its
// `place`) and check each tab and page the menu lays out against them: every row, heading and link, in the order
// laidOut gives (held to PLACED, the order the menu had when the layout named the rows), with its label and its input's
// kind, each section keeping a row on every PC, and each system mod's place naming a tab, section and anchor the menu
// has. The docs tests hold the settings page's table (docs/user/graphics-and-controls.md, game.menu.settingsTable) to
// the layout: a line for each row, in its order. The others check the values, the texts in the menu's language, the
// questions asked first (the renderer's restart question and the Output resolution preview's countdown, from its
// status), the Microphone level line, the bindings and what goes back to the game.

import { BIND, MENU_OWN, askingOf, laidOut, swapOf } from "../src/view.ts";
import { PAGES, TABS } from "../src/layout.ts";
import type { Entry, Panel } from "../src/layout.ts";
import log from "longshot/log";

type Decl = { page: string; kind: string; key: string; label: string; opens: string; [k: string]: unknown };
type Game = any;
type Assert = any;
type Node = any;

const MENU = "system/menu";

// (each row's input kind as the menu draws it, when every row has the fake renderer's state: a slider is a Slider, with
//  its own value texts when they are not its numbers; a toggle, a button and a link are the kit's Pressables)
const INPUT: Record<string, string> = { toggle: "Pressable", choice: "Choice", slider: "Slider", button: "Pressable",
  link: "Pressable", text: "TextInput" };

/** A line of a tab or page as laid out: a row by its key, or the layout's own entry (a heading, a link, a line). */
type Line = string | Entry;

/** The menu's tabs and pages. */
const PANELS: readonly Panel[] = [...TABS, ...PAGES];

/** A tab's or page's lines as laidOut gives them from the system mods' rows (`decls`), in order: a row its key, a
 *  heading, link or line the layout's entry. */
function linesOf(decls: readonly Decl[], page: string): Line[] {
  const own = new Map(PANELS.flatMap((p) => p.entries.map((e) =>
    ["heading" in e ? `h:${p.key}:${e.heading}` : "link" in e ? `l:${e.link}` : `l:${e.own}`, e] as const)));
  return laidOut(decls as any, (x) => x, page).filter((d) => d.page === page && d.kind !== "tab" && d.kind !== "page")
    .map((d) => d.mod !== MENU_OWN ? d.key : own.get(d.kind === "heading" ? `h:${page}:${d.key}` : `l:${d.key}`)!);
}

/** The rows the game gives the menu: the system mods' declarations (game.menu.systemSettings, their manifests'), each
 *  given a range its kind has. Kept for the helpers below by the last test to read them, with each tab's and page's
 *  lines. */
let system: Decl[] = [];
let lines = new Map<string, Line[]>();
function menuDecls(game: Game): Decl[] {
  system = (game.menu.systemSettings() as Decl[])
    .map((d) => ({ ...d, lo: 0, hi: d.kind === "toggle" ? 1 : d.kind === "slider" ? 2 : 3, step: 1 }));
  lines = new Map(PANELS.map((p) => [p.key, linesOf(system, p.key)]));
  return system;
}

/** The row keys laid out on the tabs and pages (menuDecls's). */
const namedKeys = (): string[] => [...lines.values()].flat().filter((e): e is string => typeof e === "string");

/** A row's declaration by its key. */
const declOf = (key: string): Decl | undefined => system.find((d) => d.key === key);

/** A tab or page of the layout by its key, with its lines as laid out (menuDecls's). */
const panelOf = (key: string): { key: string; label: string; entries: readonly Line[] } => {
  const p = PANELS.find((x) => x.key === key)!;
  return { key: p.key, label: p.label, entries: lines.get(key) ?? [] };
};

/** The page's nodes, depth first (the hosted settings root's). */
const page = (game: Game): Node[] => game.ui.nodes("settings");

/** The focus keys of the menu's inputs as drawn, in the tree's order. */
function drawnKeys(game: Game): string[] {
  return page(game).map((n) => n.props?.focusKey).filter((k): k is string => typeof k === "string");
}

/** The page's texts, in order. */
const texts = (game: Game): string[] => page(game).filter((n) => n.kind === "Text").map((n) => n.text as string);

/** Whether `want` are among `all` in that order. */
function inOrder(all: readonly string[], want: readonly string[]): boolean {
  let at = 0;
  for (const t of all)
    if (at < want.length && t === want[at])
      at++;
  return at === want.length;
}

/** The controls of the keys alone (the stick's and the camera's directions, Walk), and those with no Toggle column
 *  (Plus, Minus and the rows past the Switch's buttons but Sprint): host_sys::bindings' has_pad and has_toggle. */
const KEYS_ONLY = /^bind_(move_|cam_|walk$)/;
const TOGGLE = /^bind_(a|b|x|y|ls|rs|l|r|zl|zr|left|up|right|down|sprint)$/;

/** The focus keys a row should have (a binding's by the host's rules for its control). */
function keysOfRow(d: Decl): string[] {
  const key = d.key;
  if (d.kind === "binding")
    return [...(KEYS_ONLY.test(key) ? [] : [`${key}:pad${BIND.pad[0]}`, `${key}:pad${BIND.pad[1]}`]),
      `${key}:key${BIND.keys[0]}`, `${key}:key${BIND.keys[1]}`, ...(TOGGLE.test(key) ? [`${key}:toggle`] : []),
      `${key}:reset`];
  if (d.kind === "slider")
    return [key, `@close:${key}`];   // (its Tune button)
  if (d.kind === "line")
    return [];
  return [key];
}

/** The Play recording page's rows: the host's recordings, none in the fake (its empty line shown instead). */
const isRecording = (k: string) => k === "stop_playback" || k === "last_recording" || /^recording_\d+$/.test(k);

/** The focus keys a tab or page of the layout should have, in its order: its rows (each one the renderer has), its
 *  links; the empty recordings line while the fake host has no recordings. */
function wantKeys(page: string): string[] {
  const out: string[] = [];
  for (const e of panelOf(page).entries) {
    if (typeof e === "string" && (isRecording(e) || e === "dlss5")) {
      continue;   // (DLSS 5 is hidden where it cannot run, as in the fake: its own test)
    } else if (typeof e !== "string" && "own" in e && e.own === "no_recordings") {
      out.push(e.own);
    } else if (typeof e === "string") {
      const d = declOf(e);
      if (d)
        out.push(...keysOfRow(d));
    } else if ("link" in e && !e.shownWith) {   // (a link shown with a row: its own test, DLSS 5's)
      out.push(e.link);
    }
  }
  return out;
}

/** The section titles a tab or page shows, in order: a heading with a row after it. */
function wantSections(page: string): string[] {
  const out: string[] = [];
  let pending: string | null = null;
  for (const e of panelOf(page).entries) {
    if (typeof e !== "string" && "heading" in e) {
      pending = e.label;
      continue;
    }
    if (pending && (typeof e !== "string" || declOf(e))) {
      out.push(pending);
      pending = null;
    }
  }
  return out;
}

/** The links of the layout: (the tab or page it is on, the link). */
function links(): { from: string; link: string; opens: string; label: string }[] {
  // (a link shown only with a row on, DLSS 5 settings: its own test)
  return PANELS.flatMap((p) => p.entries.flatMap((e) =>
    "link" in e && !e.shownWith ? [{ from: p.key, link: e.link, opens: e.opens, label: e.label }] : []));
}

/** The renderer's declarations given (a text a literal, or `{ key, vars }`: made from a format), the menu open on them. */
async function started(game: Game, decls: readonly Record<string, unknown>[]) {
  game.menu.declare(decls).open(true);
  game.ui.host(MENU);
  // (the declarations are read in a frame of their own, the page's rows the frame after: drawn by the third at most)
  await game.frames(2);
  // (the declarations read in a frame of their own: the page's rows and its drawing at the frames after)
  for (let f = 0; f < 30 && (shows(game, /^(Loading…|Chargement…)$/) || !game.ui.findAll({ kind: "Tabs" }).length); f++)
    await game.frames(1);
  await drawn(game);
}

/** Frames enough for a change the menu did not make (the renderer's own) to be pushed and drawn. */
const reread = (game: Game) => game.frames(3);

/** The layout's tab `key` shown (the menu opens on its first, Graphics). */
const showTabOf = (game: Game, key: string) => showTab(game, TABS.findIndex((t) => t.key === key));

async function showTab(game: Game, index: number) {
  game.ui.change(game.ui.find({ kind: "Tabs" }), index);
  await drawn(game);
}

/** Two frames, then more until the page is drawn whole: a big page takes a few frames (the reconciler renders 2 ms of
 *  a frame at most), done once two frames in a row commit nothing */
async function drawn(game: Game) {
  await game.frames(2);
  // (two frames in a row with no commit and nothing left to render: a page switched to reads its declarations in a
  //  frame of its own first, and a big page renders over a few flushes)
  let quiet = 0;
  for (let i = 0; i < 60 && quiet < 2; i++) {
    const c = game.ui.commits;
    await game.frames(1);
    quiet = game.ui.commits === c && !game.ui.pending ? quiet + 1 : 0;
  }
}

/** A row's drawn input, by its focus key. */
const input = (game: Game, key: string): Node => game.ui.find({ focusKey: key });

/** Pressed (its confirm), and a frame for the mod to hear it and draw again. */
async function press(game: Game, key: string) {
  game.ui.activate(input(game, key));
  await drawn(game);
}

/** A text shown on the page. */
const shows = (game: Game, text: string | RegExp): boolean => page(game).some((n) => n.kind === "Text"
  && (typeof text === "string" ? n.text === text : text.test(n.text)));

/** The script's ceilings (ms): a frame of the open menu with a row that changed, and each frame as a tab or page is
 *  switched to (its rows read whole, then drawn: the reconciler renders 2 ms a frame at most, the batch's commit after
 *  it). The game's budget is 5 ms a callback.
 *
 *  How a ceiling is applied: game.scriptTime is the runtime's own count of the mod's script time each frame, on the
 *  OS's thread CPU clock (not the wall's: time the thread is not running is not counted). A cost is reduced from its
 *  samples first (steady: the median of STEADY_FRAMES frames; a start or a switch: the least of SAMPLES, each its most
 *  frame), then compared with `ceiling * game.cpuScale`. cpuScale (testing_game/cpu_ref.rs) is how much slower this
 *  PC runs a fixed piece of work now than the dev PC did quiet, when the ceilings were set (least of 9 runs, on the
 *  thread CPU clock, at least 1): a busy or slower PC raises it, so 2.95 ms passes 2.5 at a scale of 1.18 or more. The
 *  log line prints the scale, so a pass near the ceiling shows by how much it was scaled. */
const STEADY_MS = 1;
/** An idle frame's (the menu open, nothing changed): nothing is rendered or read, the script hardly runs. */
const IDLE_MS = 0.1;
/** A tab shown again: its declarations as laid out before, its rows read the frame before its drawing (the Graphics
 *  tab's 58 rows). */
const SWITCH_MS = 4.5;
/** A tab's first showing (a generation's): its declarations read and laid out, then its rows read with its first
 *  drawing (the Graphics tab's 58 rows: 4.49 ms on the dev PC, 5.35 on a busy one). */
const FIRST_MS = 5.5;
const START_MS = 8;

/** The most script CPU (ms) in the frames since `from` (an index of game.scriptTime's frames). */
function mostSince(game: Game, from: number): number {
  return Math.max(0, ...(game.scriptTime.frames as number[]).slice(from));
}

/** The middle of the frames' script CPU since `from`: a steady state's, one slow frame of a busy PC (paging, another
 *  job) left out, a real slowdown of every frame not. */
function medianSince(game: Game, from: number): number {
  const f = [...(game.scriptTime.frames as number[]).slice(from)].sort((a, b) => a - b);
  return f.length ? f[f.length >> 1] : 0;
}

/** Times measured again (the least kept): a cost is the code's at its least, what a busy PC adds is not (the first
 *  measure is a warm-up: the engine compiling the code, left out). A real 2x slowdown is 2x in every sample. */
const SAMPLES = 5;

/** The steady frames measured (their median kept): enough that a few slow ones of a busy PC move it little. */
const STEADY_FRAMES = 60;


// (the settings page's table, docs/user/graphics-and-controls.md: a line for each row of these tabs and the Controls
//  page, in the layout's order; the Debug tab's lines end it, unchecked here but for Damage taken)
const TABLE_PAGES = ["graphics", "audio", "gameplay", "controls", "controls_page", "nfc"];
// (Restart and Quit are actions with no choice to list; the menu's own lines by their labels)
const ACTIONS = new Set(["Restart", "Quit"]);
const OWN_LABELS: Record<string, string> = { microphone_level: "Microphone level" };
// (the lines with no default: actions and the meter)
const NO_DEFAULT = new Set(["Motion", "Controller speaker", "Controls", "Discord status", "Bug report", "Tap tag", "Remove tag",
  "Scan tag on controller", "Compare ReShade Preset", "Rescan ReShade presets", "Microphone level"]);

/** The table's lines ([tab, option, choices, default]), up to the Debug tab's unless `debug`. */
function tableLines(game: Game, debug = false): string[][] {
  const lines = game.menu.settingsTable() as string[][];
  const at = lines.findIndex((c) => c[0] === "Debug");
  return debug || at < 0 ? lines : lines.slice(0, at);
}

/** The labels of a page's rows and links in the layout's order (the bindings' grid has lines of its own; a row no
 *  system mod declares, none). */
function tableRows(page: string, decls: ReadonlyMap<string, Decl>): string[] {
  const out: string[] = [];
  for (const e of panelOf(page).entries) {
    if (typeof e === "string") {
      const d = decls.get(e);
      if (d && d.kind !== "binding")
        out.push(d.label);
    } else if ("link" in e) {
      out.push(e.label);
    } else if ("own" in e) {
      out.push(OWN_LABELS[e.own] ?? e.own);
    }
  }
  return out;
}

/** Each tab's and page's lines as the menu laid them out from the system mods' rows when layout.ts named each row
 *  (the menu mod's commit before rows went by their places alone), and still: a row by its key, a heading "# key", a
 *  link "> key", one of the menu's own lines "= key". A row moved on purpose is moved here too. */
const PLACED: Record<string, readonly string[]> = {
  graphics: [
    "quality_preset", "# resolution", "ultrawide", "output_res", "custom_output_size", "handheld_profile", "dlss",
    "dlss_model", "fsr4_model", "dlss_pre_bloom", "dynamic_resolution", "resolution", "sharpness", "dlss5",
    "> dlss5_settings", "# framegen", "frame_generation", "frame_generation_multiplier", "frame_generation_target",
    "frame_generation_by", "frame_rate_cap", "nvidia_reflex", "amd_anti-lag_2", "# screen", "fullscreen",
    "fullscreen_monitor", "crt_filter", "crt_lines", "ultrawide_menus", "hud_layout", "hud_health_x", "hud_health_y",
    "hud_health_scale", "hud_buttons_x", "hud_buttons_y", "hud_buttons_scale", "hud_minimap_x", "hud_minimap_y",
    "hud_minimap_scale", "reset_hud_placement", "vsync", "upscaling", "# hdr", "hdr", "hdr_paper_white",
    "hdr_peak_brightness", "hdr_contrast", "hdr_tone_mapper", "# accessibility", "colour_vision", "# post_processing",
    "reshade_preset", "reshade_compare", "reshade_user_pick", "reshade_rescan", "# detail", "anisotropic_filtering",
    "grass_distance", "shadow_resolution", "shadow_steady_fit", "tree_shadow_smoothing", "tree_shadow_radius",
    "character_shadow_bias", "sun_shadow_bias", "> sim_turf_settings", "# gpu", "gpu_device", "headset",
  ],
  audio: [
    "volume", "mute_in_background", "output_device", "audio_output", "> controller_speaker", "microphone",
    "microphone_gain", "test_microphone", "= microphone_level",
  ],
  gameplay: [
    "fps_counter", "fps_counter_position", "fps_counter_size", "> fps_details", "menu_size", "menu_theme",
    "game_speed", "game_language", "menu_language", "> discord_settings", "pause_in_background", "field_of_view",
    "text_speed", "text_size", "skip_title_screen", "area_name_banner", "skip_opening", "bug_report", "restart",
    "quit",
  ],
  controls: [
    "controller_in_background", "keyboard", "mouse_camera", "disable_camera_centering", "mouse_sensitivity",
    "invert_mouse_vertical", "invert_mouse_horizontal", "invert_camera_x", "invert_camera_y", "camera_speed",
    "stick_dead_zone", "stick_range", "vibration", "rumble_strength", "test_vibration", "dualsense_hd_haptics",
    "> motion", "walk_mode", "walk_speed", "sprint", "> controls_page", "menu_shortcut", "controller_menu_button",
    "compact_menu_key", "command_palette_key",
  ],
  nfc: [
    "nfc_tag", "tap_tag", "remove_tag", "scan_tag",
  ],
  debug: [
    "autosave:", "# developer", "save_pipeline_list", "game_queue_priority", "frame_pacing", "threaded_rendering",
    "descriptor_reuse", "sampler_cache", "robust_buffers", "present_queue", "astc_as_rgba8", "intel_shader_compiles",
    "intel_quick_compute_builds", "weak_laptop", "overlay", "# input_recording", "record_input", "> play_recording",
    "drift_correction", "debug_tools", "heart_protection", "damage_taken", "no-clip_flight", "return_to_mark",
    "clock_hour", "set_time", "pouch_item", "pouch_change", "change_quantity", "free_camera", "teleport_to",
    "teleport", "switch_age", "inventory_equipment", "inventory_items", "inventory_masks", "inventory_upgrades",
    "inventory_quest", "inventory_more_upgrades", "inventory_amount", "movement_speed", "mark_position",
  ],
  motion: [
    "motion_controls", "motion_sensitivity_x", "motion_sensitivity_y", "invert_motion_x", "invert_motion_y",
    "motion_deadzone",
  ],
  controller_speaker: [
    "pad_speaker_volume", "pad_speaker_sync", "pad_speaker_headphones", "pad_speaker_headphone_volume",
    "pad_speaker_navi_voice", "pad_speaker_navi_sound", "pad_speaker_target", "pad_speaker_ocarina",
    "pad_speaker_pickup", "pad_speaker_item", "pad_speaker_fairy", "pad_speaker_ui", "pad_speaker_agony",
    "pad_speaker_low_health", "pad_speaker_fishing", "pad_speaker_bottle",
  ],
  fps_details: [
    "version_and_hardware_at_every_level", "vram_line", "textures_line", "draws_line", "dispatches_line",
    "render_passes_line", "draws_skipped_line", "texture_uploads_line", "pipelines_built_line", "gpu_slot_waits_line",
    "queue_submits_line", "write-backs_line", "cpu_and_gpu_lines", "render_lines",
  ],
  dlss5_settings: [
    "dlss5_preset", "dlss5_resolution", "dlss5_detail", "dlss5_colour", "dlss5_style", "dlss5_strengths",
    "dlss5_intensity", "dlss5_local_structure", "dlss5_local_tone", "dlss5_skin", "dlss5_auto_mask",
    "dlss5_highlight", "dlss5_model",
  ],
  recordings: [
    "stop_playback", "last_recording", "= no_recordings",
  ],
  sim_turf_settings: [
    "sim_turf_actor_renderer", "sim_turf_actor_preset", "sim_turf_actor_blades", "sim_turf_actor_reach",
    "sim_turf_actor_fade_start",
  ],
  discord_settings: [
    "text", "image", "imageText", "appId", "modsMaySet",
  ],
  controls_page: [
    "layout_preset", "button_prompts", "# bindings", "bind_a", "bind_b", "bind_x", "bind_y", "bind_l", "bind_r",
    "bind_zl", "bind_zr", "bind_plus", "bind_minus", "bind_ls", "bind_rs", "bind_up", "bind_down", "bind_left",
    "bind_right", "bind_move_up", "bind_move_down", "bind_move_left", "bind_move_right", "bind_cam_up",
    "bind_cam_down", "bind_cam_left", "bind_cam_right", "bind_walk", "bind_sprint", "bind_note_l", "bind_note_r",
    "bind_note_a", "bind_note_y", "bind_note_x", "bind_toggle_hud", "bindings_reset",
  ],
};

/** A laid-out line as PLACED writes it. */
const tagOf = (e: Line): string => typeof e === "string" ? e : "heading" in e ? `# ${e.heading}` : "link" in e
  ? `> ${e.link}` : `= ${e.own}`;

/** The system mods' settings that are no row of the menu, and why: each looked at when it is added. (A hidden setting,
 *  `hidden = true`, is none: the menu is never handed it, and its manifest refuses it a place.) */
const NOT_ROWS: Record<string, string> = {};
/** The kinds the menu has no input for: a keybind is rebound on the Mods tab's Keybinds page, every mod's together. */
const NOT_ROW_KINDS = new Set(["keybind"]);

export default {
  "layout: every tab draws its rows, headings and links in the menu's own order, each with its label": async (game: Game,
    assert: Assert) => {
    const decls = menuDecls(game);
    await started(game, decls);
    assert.deepEqual(game.ui.find({ kind: "Tabs" }).props.options, TABS.map((t) => t.label), "the layout's tabs");
    for (const [i, tab] of TABS.entries()) {
      await showTab(game, i);
      if (tab.key === "mods") {
        assert.equal(game.ui.findAll({ kind: "Slot", name: "mods" }).length, 1,
          "the Mods tab's body is the slot system/mods-tab fills");
        continue;
      }
      const own = tab.key === "debug" ? ["@about"] : [];   // (the menu mod's own About page, the Debug tab's last line)
      assert.deepEqual(drawnKeys(game), [...wantKeys(tab.key), ...own], `the ${tab.key} tab's inputs and their order: ${JSON.stringify(drawnKeys(game))}`);
      assert.ok(inOrder(texts(game), wantSections(tab.key)), `the ${tab.key} tab's sections`);
      for (const e of panelOf(tab.key).entries) {
        const d = typeof e === "string" ? declOf(e) : undefined;
        if (!d || !INPUT[d.kind] || d.key === "dlss5")
          continue;
        const n = input(game, d.key);
        assert.equal(n.kind, INPUT[d.kind], `${d.key}'s input`);
        // (a button's text is its label, then the value the game gives it: Test vibration's "No controller")
        if (d.kind === "button")
          assert.ok(game.ui.text(n).startsWith(d.label), `${d.key}'s label: ${JSON.stringify(game.ui.text(n))}`);
        else
          assert.equal(n.props.label, d.label, `${d.key}'s label`);
      }
      for (const l of links().filter((x) => x.from === tab.key))
        assert.equal(game.ui.text(input(game, l.link)), `${l.label} >`, `${l.link}: a link, its page's title`);
    }
  },

  "layout: each tab and page lays its rows out where they were (PLACED), each row by its place": async (game: Game,
    assert: Assert) => {
    menuDecls(game);
    for (const p of PANELS)
      assert.deepEqual(panelOf(p.key).entries.map(tagOf), PLACED[p.key] ?? [],
        `the ${p.key} ${TABS.includes(p) ? "tab" : "page"}`);
    assert.deepEqual(Object.keys(PLACED).filter((k) => !PANELS.some((p) => p.key === k)), [],
      "PLACED's tabs and pages");
  },

  "layout: every system mod's setting is a row on a tab or page, once, its place naming what the menu has": async (
    game: Game, assert: Assert) => {
    // (a setting with no place, or a place naming a tab, heading or anchor the menu has not, was nowhere or at a page's
    //  end: Discord's rows, four shadow tuning rows and the mod inspector's Corner line were missing that way)
    const decls = menuDecls(game);
    const named = namedKeys();
    assert.equal(new Set(named).size, named.length, "each key once");
    const on = new Map(PANELS.map((p) => [p.key, new Set(panelOf(p.key).entries.flatMap((e) =>
      typeof e === "string" ? [e] : "link" in e ? [e.link] : "own" in e ? [e.own] : []))]));
    for (const d of decls) {
      if (d.key in NOT_ROWS || NOT_ROW_KINDS.has(d.kind))
        continue;
      const panel = PANELS.find((p) => p.key === d.page);
      if (!panel || d.page === "mods") {
        assert.ok(false, `${d.mod}: ${d.key}'s place's tab ${JSON.stringify(d.page)} is no tab or page of the menu`);
        continue;
      }
      if (d.section)
        assert.ok(panel.entries.some((e) => "heading" in e && e.heading === d.section),
          `${d.mod}: ${d.key}'s section ${JSON.stringify(d.section)} is no heading of ${d.page}`);
      for (const anchor of [d.after, d.before])
        if (typeof anchor === "string")
          assert.ok(on.get(d.page)?.has(anchor),
            `${d.mod}: ${d.key}'s anchor ${JSON.stringify(anchor)} is no row of ${d.page}`);
      assert.ok(on.get(d.page)?.has(d.key), `${d.mod}: ${d.key}: laid out on ${d.page}`);
    }
    for (const u of game.menu.unplacedSettings() as { mod: string; key: string; kind: string }[])
      assert.ok(u.key in NOT_ROWS || NOT_ROW_KINDS.has(u.kind), `${u.mod}: ${u.key} has no place: no tab shows it`);
    for (const k of Object.keys(NOT_ROWS))
      assert.ok([...decls, ...game.menu.unplacedSettings()].some((d: { key: string }) => d.key === k),
        `NOT_ROWS: ${k} is no system mod's setting any more: take it off`);
    assert.ok(links().some((l) => l.link === "controls_page"), "the Controls page's link is controls_page");
  },

  "docs: the settings page's table has a line for each row of the tabs, in the layout's order": async (game: Game,
    assert: Assert) => {
    const decls = new Map(menuDecls(game).map((d) => [d.key, d]));
    const lines = tableLines(game);
    assert.ok(lines.length > 40, `the table read: ${lines.length} lines`);
    const listed = new Set(lines.map((c) => c[1]));
    const rows = TABLE_PAGES.flatMap((p) => tableRows(p, decls));
    assert.ok(rows.length > 40 && rows.includes("Quality preset"), "the layout's rows read");
    assert.deepEqual(rows.filter((r) => !listed.has(r) && !ACTIONS.has(r)), [], "rows with no line in the table");
    const shown = new Set(rows);
    assert.deepEqual(lines.map((c) => c[1]).filter((o) => !shown.has(o)), [], "lines for rows the menu no longer has");
    // (the Controls page's rows are listed among the Controls tab's)
    const page = new Set(tableRows("controls_page", decls));
    const order = TABLE_PAGES.filter((p) => p !== "controls_page").flatMap((p) => tableRows(p, decls))
      .filter((r) => !ACTIONS.has(r) && !page.has(r));
    assert.deepEqual(lines.map((c) => c[1]).filter((o) => !page.has(o)), order, "the layout's order");
    for (const c of lines) {
      assert.equal(c.length, 4, `${c[1]}: four cells`);
      assert.ok(c[2] && (c[3] || NO_DEFAULT.has(c[1])), `${c[1]}: its choices and its default`);
    }
  },

  "docs: Damage taken is listed on the Debug tab, where its mod places it": async (game: Game, assert: Assert) => {
    let tab = "";
    const found: string[][] = [];
    for (const c of tableLines(game, true)) {
      tab = c[0] || tab;
      if (c[1].includes("Damage taken"))
        found.push([tab, c[1], c[3]]);
    }
    assert.deepEqual(found, [["Debug", "Player: Damage taken", "Normal"]], "its line");
    const d = (game.menu.systemSettings() as Decl[]).find((x) => x.key === "damage_taken");
    assert.ok(d && d.page === "debug" && (d.choices as string[]).includes("Normal"), "system/damage places it on Debug");
  },

  "layout: every section keeps a row on every PC": async (game: Game, assert: Assert) => {
    // (a row with needs, shownIf or choiceNeeds can be hidden, and one no mod declares is a mod's that may be off: a
    //  section of only such rows would show its title over nothing on a GPU without them)
    const decls = new Map(menuDecls(game).map((d) => [d.key, d]));
    const always = (k: string) => { const d = decls.get(k); return !!d && !d.needs && !d.shownIf && !d.choiceNeeds; };
    for (const p of PANELS) {
      const entries = panelOf(p.key).entries;
      entries.forEach((e, i) => {
        if (typeof e === "string" || !("heading" in e))
          return;
        const end = entries.findIndex((x, j) => j > i && typeof x !== "string" && "heading" in x);
        const rows = entries.slice(i + 1, end < 0 ? undefined : end).filter((x): x is string => typeof x === "string");
        assert.ok(rows.some(always), `${p.key}: the section ${e.label} has a row always shown`);
      });
    }
  },

  "layout: a row goes where its place says": async (game: Game, assert: Assert) => {
    // (laidOut alone: before or after a row or link, several there by their order; at its section's end, by its order;
    //  no section the page's top; an anchor not on the page, or anchors in a loop, no anchor; a section the page has
    //  not, its end; a page the menu has not, nowhere)
    void game;
    const row = (page: string, key: string, place: Record<string, unknown> = {}) => ({ key, page, section: "",
      kind: "toggle", label: key, help: "", lo: 0, hi: 1, step: 1, default: 0, choices: [], opens: "", verb: "",
      confirm: "", unit: null, mod: "system/x", after: null, before: null, order: 0, flags: { restart: false,
        presetExempt: false, stopsAtEnds: false, wraps: false, commitOnRelease: false, hints: false, game: true,
        live: false }, ...place }) as any;
    const out = laidOut([
      row("controls", "invert_camera_y"),
      row("controls", "sprint", { before: "controls_page", order: 240 }),
      row("controls", "walk_mode", { before: "controls_page", order: 220 }),
      row("controls", "menu_shortcut", { after: "controls_page" }),
      row("controls", "loop_a", { after: "loop_b" }),
      row("controls", "loop_b", { after: "loop_a" }),
      row("graphics", "crt_filter", { section: "screen", order: 10 }),
      row("graphics", "vsync", { section: "screen" }),
      row("graphics", "crt_lines", { after: "crt_filter" }),
      row("graphics", "quality_preset"),
      row("graphics", "hdr", { section: "hdr" }),
      row("graphics", "late", { section: "no_such_heading" }),
      row("gameplay", "area_name_banner", { after: "no_such_row" }),
      row("gameplay", "fps_counter_size"),
      row("nowhere", "lost"),
    ], (x) => x);
    const keys = (page: string) => out.filter((d) => d.page === page).map((d) => d.key);
    assert.deepEqual(keys("controls"), ["motion", "walk_mode", "sprint", "controls_page", "menu_shortcut",
      "invert_camera_y", "loop_a", "loop_b"], "before and after a link, each in its order; a loop at the top's end");
    assert.deepEqual(keys("graphics"), ["quality_preset", "resolution", "dlss5_settings", "framegen", "screen", "vsync",
      "crt_filter", "crt_lines", "hdr", "hdr", "accessibility", "post_processing", "detail", "sim_turf_settings", "gpu",
      "late"], "the page's top, its sections' ends in order (the headings are the layout's), a row after a row");
    assert.equal(out.find((d) => d.key === "crt_lines")?.section, "screen", "an anchored row in its anchor's section");
    assert.equal(out.find((d) => d.key === "late")?.section, "gpu", "a section the page has not: the page's end");
    assert.deepEqual(keys("gameplay"), ["discord_settings", "area_name_banner", "fps_counter_size", "fps_details"],
      "an anchor not on the page: none (Discord status's link, after Menu language, at the top's end)");
    assert.ok(!out.some((d) => d.key === "lost"), "a page the menu has not: not shown");
    assert.deepEqual(out.filter((d) => d.kind === "tab").map((d) => d.key), TABS.map((t) => t.key), "the tabs first");
  },

  "cost: the Graphics tab's full rows, read again and redrawn, and each tab and page switched to, stay under the ceilings":
  async (game: Game, assert: Assert) => {
    // (the system mods' rows and, as the area mods' settings add, 200 more on a page of their own: read at the start)
    const extra: Decl[] = Array.from({ length: 200 }, (_, i) => ({ page: "@areas", kind: i % 2 ? "toggle" : "choice",
      key: `area_${i}`, label: `Area setting ${i}`, opens: "", help: `What area setting ${i} does.`, lo: 0,
      hi: i % 2 ? 1 : 3, step: 1 }));
    const decls = [...menuDecls(game), ...extra];
    await started(game, decls);
    // (the start: the declarations read in a frame of their own, then the shown tab's rows. The first is the warm-up;
    //  the menu closed and opened again SAMPLES times, the least kept)
    const opens: number[] = [];
    for (let k = 0; k < SAMPLES; k++) {
      game.menu.open(false);
      await game.frames(2);
      const from = game.scriptTime.frames.length;
      game.menu.open(true);
      game.ui.host(MENU);
      await drawn(game);
      opens.push(mostSince(game, from));
    }
    const boot = Math.min(...opens);
    await showTab(game, 0);
    await game.frames(5);
    // (steady: one row changed each frame, pushed and drawn again)
    const toggle = decls.find((d) => d.page === "graphics" && d.kind === "toggle");
    assert.ok(toggle, "the Graphics tab has a toggle");
    game.menu.status({ micState: 0 });
    const steadyFrom = game.scriptTime.frames.length;
    for (let i = 0; i < STEADY_FRAMES; i++) {
      game.menu.setRow(toggle!.key, { value: i % 2 });
      await game.frames(1);
    }
    const steady = medianSince(game, steadyFrom);
    // (idle: the menu open on the same page, nothing changed)
    await game.frames(2);
    const idleFrom = game.scriptTime.frames.length;
    await game.frames(STEADY_FRAMES);
    const idle = medianSince(game, idleFrom);
    // (each tab switched to, first shown and shown again, then each page a link opens: read, then drawn)
    const tabs = TABS;
    let serial = 0;
    const fresh = () => [{ ...decls[0]!, label: `${decls[0]!.label} ${++serial}` }, ...decls.slice(1)];
    const switches: string[] = [];
    let switchMost = 0;
    const least = new Map<string, number>();
    const keep = (what: string, ms: number) => least.set(what, Math.min(least.get(what) ?? Infinity, ms));
    // (each tab first shown: declared again with a label changed, a new generation, so it is read and laid out anew;
    //  then shown again, laid out as before)
    const firsts = new Map<string, number>();
    for (let k = 0; k <= SAMPLES; k++) {   // (k 0: the warm-up, not kept)
      for (const [i, tab] of tabs.entries()) {
        await showTab(game, (i + 1) % tabs.length);   // (away, then to it)
        game.menu.declare(fresh());
        await game.frames(2);
        const reads = game.menu.reads.decls;
        let from = game.scriptTime.frames.length;
        await showTab(game, i);
        await game.frames(2);
        assert.ok(tab.key === "mods" || game.menu.reads.decls > reads, `${tab.key}: read anew`);
        if (k > 0)
          firsts.set(tab.key, Math.min(firsts.get(tab.key) ?? Infinity, mostSince(game, from)));
        await showTab(game, (i + 1) % tabs.length);
        from = game.scriptTime.frames.length;
        await showTab(game, i);
        await game.frames(2);
        if (k > 0)
          keep(tab.key, mostSince(game, from));
      }
    }
    for (const link of links()) {
      const tab = tabs.findIndex((t) => t.key === link.from);
      if (tab < 0)
        continue;
      for (let k = 0; k <= SAMPLES; k++) {
        await showTab(game, tab);
        const from = game.scriptTime.frames.length;
        await press(game, link.link);
        await game.frames(2);
        if (k > 0)
          keep(link.opens, mostSince(game, from));
        game.ui.activate(game.ui.find({ focusKey: "@back" }));
        await drawn(game);
      }
    }
    for (const [what, ms] of least) {
      switches.push(`${what} ${ms.toFixed(2)}`);
      switchMost = Math.max(switchMost, ms);
    }
    const firstMost = Math.max(0, ...firsts.values());
    const cpuScale = game.cpuScale;   // (measured now, beside the samples: one value for every ceiling)
    // (in the test's log, for the job's: the numbers whatever the outcome, and the scale the ceilings are multiplied by)
    log.info(`menu cost: start ${boot.toFixed(2)} ms at least of ${SAMPLES} (${opens.map((o) => o.toFixed(2)).join(", ")}) (ceiling ${START_MS}); steady ${steady.toFixed(2)} ms (median of ${STEADY_FRAMES}) (ceiling ${STEADY_MS}); idle ${idle.toFixed(3)} ms (ceiling ${IDLE_MS}); switched to: ${switches.join(", ")} `
      + `ms (ceiling ${SWITCH_MS}); first shown: ${[...firsts].map(([w, ms]) => `${w} ${ms.toFixed(2)}`).join(", ")} ms `
      + `(ceiling ${FIRST_MS}); each ceiling x${cpuScale.toFixed(2)} (cpuScale)`);
    // (the start: the declarations' read and the first flush, which the game gives a start's longer budget)
    assert.ok(boot < START_MS * cpuScale, `the start's script CPU ${boot.toFixed(2)} ms, under ${(START_MS * cpuScale).toFixed(2)} ms`);
    assert.ok(steady < STEADY_MS * cpuScale, `a steady frame's script CPU ${steady.toFixed(2)} ms, under ${(STEADY_MS * cpuScale).toFixed(2)} ms`);
    assert.ok(idle < IDLE_MS * cpuScale, `an idle frame's script CPU ${idle.toFixed(3)} ms, under ${(IDLE_MS * cpuScale).toFixed(2)} ms`);
    assert.ok(firstMost < FIRST_MS * cpuScale, `a tab's first showing's script CPU ${firstMost.toFixed(2)} ms, under ${(FIRST_MS * cpuScale).toFixed(2)} ms`);
    assert.ok(switchMost < SWITCH_MS * cpuScale, `a switch's script CPU ${switchMost.toFixed(2)} ms, under ${(SWITCH_MS * cpuScale).toFixed(2)} ms`);
  },

  "layout: every page a link opens draws its rows under Back, and Back comes up again": async (game: Game,
    assert: Assert) => {
    await started(game, menuDecls(game));
    assert.ok(PAGES.length >= 6, "the menu's pages");
    for (const l of links()) {
      const at = TABS.findIndex((t) => t.key === l.from);
      if (at < 0)
        continue;   // (a page only another page links: none today)
      await showTab(game, at);
      await press(game, l.link);
      const p = panelOf(l.opens);
      assert.ok(shows(game, p.label), `the page ${p.key}'s title`);
      assert.deepEqual(drawnKeys(game), ["@back", ...wantKeys(p.key)], `the page ${p.key}`);
      assert.ok(inOrder(texts(game), wantSections(p.key)), `the page ${p.key}'s sections`);
      await press(game, "@back");
      assert.equal(game.ui.findAll({ kind: "Tabs" }).length, 1, `Back from ${p.key}: the tabs again`);
    }
  },

  "DLSS 5: its settings link shows while DLSS 5 is shown and On, and opens its page, the preset at the top": async (
    game: Game, assert: Assert) => {
    // (main's gpu/vk/menu/dlss5.cpp rows, the graphics mod's settings now: DLSS 5 on the Graphics tab after Sharpness,
    // the rest on the DLSS 5 settings page; settings_host hides them where DLSS 5 cannot run, and locks the preset
    // while there is no Custom set and the strengths away from Applied)
    const decls = [
      { page: "graphics", kind: "choice", key: "dlss", label: "Upscaler", opens: "", default: 2,
        choices: ["Game's", "DLSS", "DLAA", "FSR 3.1", "FSR 4", "FSR 4 AA", "Off"] },
      { page: "graphics", kind: "slider", key: "sharpness", label: "Sharpness", opens: "", lo: 0, hi: 100, step: 10, unit: "%" },
      { page: "graphics", kind: "toggle", key: "dlss5", label: "DLSS 5", opens: "" },
      { page: "graphics", kind: "toggle", key: "vsync", label: "V-Sync", opens: "" },
      ...["dlss5_preset", "dlss5_resolution", "dlss5_detail", "dlss5_style", "dlss5_strengths", "dlss5_intensity",
        "dlss5_skin", "dlss5_model"]
        .map((key) => ({ page: "dlss5_settings", kind: /preset|style|strengths|model/.test(key) ? "choice" : "slider", key,
          label: key, opens: "", lo: 0, hi: 2, step: 1, choices: key === "dlss5_preset" ? ["Default", "Custom"] : [] })),
    ];
    await started(game, decls);
    const graphics = () => drawnKeys(game).filter((k) => !k.startsWith("@close:"));
    assert.ok(inOrder(graphics(), ["sharpness", "dlss5", "vsync"]), "DLSS 5 after Sharpness");
    assert.ok(!graphics().includes("dlss5_settings"), "DLSS 5 Off: no link to its page");
    game.menu.setRow("dlss5", { value: 1 });
    await reread(game);
    assert.ok(inOrder(graphics(), ["dlss5", "dlss5_settings", "vsync"]), `On: its link right after it: ${graphics()}`);
    assert.equal(game.ui.text(input(game, "dlss5_settings")), "DLSS 5 settings >", "a link, its page's title");
    game.menu.setRow("dlss5_preset", { value: 0, locked: "Change a row below to make your Custom set." });
    await press(game, "dlss5_settings");
    assert.ok(shows(game, "DLSS 5 settings"), "the page's title");
    assert.deepEqual(drawnKeys(game).filter((k) => !k.startsWith("@close:")), ["@back", "dlss5_preset", "dlss5_resolution",
      "dlss5_detail", "dlss5_style", "dlss5_strengths", "dlss5_intensity", "dlss5_skin", "dlss5_model"],
      "the preset first, the model last");
    assert.equal(input(game, "dlss5_preset").props.disabled, true, "no Custom set: the preset waits");
    assert.equal(input(game, "dlss5_intensity").props.disabled, true,
      `Model strengths away from Applied (the game's lock): the strengths wait: ${JSON.stringify(input(game, "dlss5_intensity").props)}`);
    assert.notEqual(input(game, "dlss5_detail").props.disabled, true);
    await press(game, "@back");
    game.menu.setRow("dlss5_strengths", { value: 2 });
    await reread(game);
    await press(game, "dlss5_settings");
    assert.notEqual(input(game, "dlss5_intensity").props.disabled, true, "at Applied: sent");
    await press(game, "@back");
    game.menu.setRow("dlss", { value: 6 });
    await reread(game);
    assert.ok(!graphics().includes("dlss5") && !graphics().includes("dlss5_settings"),
      "an Upscaler DLSS 5 does not run behind (Off): neither its row nor its link");
  },

  "the Play recording page says none yet while there is none, and its press records one": async (game: Game,
    assert: Assert) => {
    // (the page's rows are the host's recordings: none yet)
    await started(game, [{ page: "debug", kind: "button", key: "record_input", label: "Record input", opens: "" }]);
    await showTab(game, TABS.findIndex((t) => t.key === "debug"));
    await press(game, "play_recording");
    await reread(game);
    assert.deepEqual(drawnKeys(game), ["@back", "no_recordings"], "only the empty line");
    assert.ok(shows(game, "No recordings yet"));
    await press(game, "no_recordings");
    assert.deepEqual(game.menu.asked, ["record 1"], "Record input's press: a recording started");
    game.menu.setRecordings({ files: ["recordings/20261121-131333-HyruleField_Child.jsonl"] });
    await reread(game);
    assert.deepEqual(drawnKeys(game), ["@back", "recording_1"], "a recording: the empty line goes");
    assert.ok(shows(game, "21 Nov 13:13 \u00b7 HyruleField Child"), "named by its date and map");
    game.menu.setRecordings({ files: ["recordings/20261121-131333-HyruleField_Child.jsonl"], playAnswer: -2 });
    await press(game, "recording_1");
    await reread(game);
    assert.deepEqual(game.menu.asked.slice(1), ["play recordings/20261121-131333-HyruleField_Child.jsonl 1"],
      "played with Drift correction's default, every update");
    // (a playback started: the press closes the menu, which opens again on the page it kept)
    game.menu.setRecordings({ files: ["recordings/20261121-131333-HyruleField_Child.jsonl"] });
    await press(game, "recording_1");
    game.menu.open(false);
    await reread(game);
    game.menu.setRecordings({ files: ["recordings/20261121-131333-HyruleField_Child.jsonl"], mode: 2, started: true,
      frame: 60, end: 600, path: "recordings/20261121-131333-HyruleField_Child.jsonl" });
    await reread(game);
    game.menu.open(true);
    await reread(game);
    assert.deepEqual(drawnKeys(game), ["@back", "stop_playback", "last_recording", "recording_1"],
      "opened again while it plays: Stop playback shown");
    // (while it plays: Stop playback first, then the last recording (the one playing) and the folder's)
    game.menu.setRecordings({ files: ["recordings/20261121-131333-HyruleField_Child.jsonl"], mode: 2, started: true,
      frame: 60, end: 600, path: "recordings/20261121-131333-HyruleField_Child.jsonl" });
    await reread(game);
    assert.deepEqual(drawnKeys(game), ["@back", "stop_playback", "last_recording", "recording_1"],
      "Stop playback shown while one plays");
    assert.ok(shows(game, "Stop playback"));
  },

  "Back on a page is its @back control's; on the tabs it is the menu's own": async (game: Game, assert: Assert) => {
    await started(game, [{ page: "motion", kind: "choice", key: "motion_controls", label: "Motion controls", opens: "" }]);
    await showTab(game, TABS.findIndex((t) => t.key === "controls"));
    await press(game, "motion");
    game.ui.nav("back");
    await drawn(game);
    assert.equal(game.ui.findAll({ kind: "Tabs" }).length, 1, "Back pressed the page's @back");
  },

  "Back from a link's page gives the focus to that link: Enter opens it again": async (game: Game, assert: Assert) => {
    await started(game, [{ page: "motion", kind: "choice", key: "motion_controls", label: "Motion controls", opens: "" }]);
    await showTab(game, TABS.findIndex((t) => t.key === "controls"));
    await press(game, "motion");
    game.ui.nav("back");
    await drawn(game);
    assert.equal(input(game, "motion").props.autoFocus, true, "the link come back from is chosen");
    game.ui.nav("confirm");
    await drawn(game);
    assert.ok(game.ui.findAll({ kind: "Tabs" }).length === 0 || shows(game, "Motion controls"),
      "Enter opened its page again (the focus was on the link, not lost)");
    assert.ok(shows(game, "Motion controls"), "its page");
  },

  "a tab or page switched to is drawn from its top: never the old page's rows, nor only its buttons": async (game: Game, assert: Assert) => {
    // (each frame after the switch shows the page before, until the menu draws again, or the new page from its top: a
    //  frame of the new page drawn with the old page's rows showed only its buttons and lines, a flash on every switch;
    //  a big page is drawn over two or three frames, its top first (the reconciler renders 2 ms a frame at most))
    const decls = menuDecls(game);
    await started(game, decls);
    const tabs = TABS;
    const keysOf = (tab: Panel) => tab.key === "mods" ? [] : [...wantKeys(tab.key), ...(tab.key === "debug" ? ["@about"] : [])];
    const watch = async (what: string, before: string[], after: string[]) => {
      // (8 frames at least, then until nothing is left to render: a flush renders a slice of the page)
      for (let f = 1; f <= 8 || (game.ui.pending && f <= 80); f++) {
        await game.frames(1);
        const drawn = drawnKeys(game);
        if (JSON.stringify(drawn) !== JSON.stringify(before))
          assert.deepEqual(drawn, after.slice(0, drawn.length), `${what}, frame ${f}: the new page, from its top: ${JSON.stringify(drawn)}`);
      }
      assert.deepEqual(drawnKeys(game), after, `${what}: drawn`);
    };
    let at = 0;
    for (const [i, tab] of [...tabs.entries()].slice(1)) {
      game.ui.change(game.ui.find({ kind: "Tabs" }), i);
      await watch(`${tabs[at]!.key} to ${tab.key}`, keysOf(tabs[at]!), keysOf(tab));
      at = i;
    }
    const link = links().find((l) => tabs.some((t) => t.key === l.from))!;
    const home = keysOf(tabs.find((t) => t.key === link.from)!);
    await showTab(game, tabs.findIndex((t) => t.key === link.from));
    game.ui.activate(input(game, link.link));
    await watch(`the page ${link.opens}`, home, ["@back", ...wantKeys(link.opens)]);
    game.ui.activate(input(game, "@back"));
    await watch(`Back from ${link.opens}`, ["@back", ...wantKeys(link.opens)], home);
  },

  "a row's texts are its declaration's: labels, choices, values, help and why it is locked": async (game: Game, assert: Assert) => {
    await started(game, [
      { page: "graphics", section: "resolution", kind: "choice", key: "output_res", label: "Ausgabe", opens: "",
        choices: ["Nativ", "1080p", "4K"], help: "Die Größe." },
      { page: "graphics", kind: "toggle", key: "vsync", label: "VSync", opens: "" },
      { page: "graphics", kind: "slider", key: "fov", label: "Sichtfeld", opens: "", lo: 60, hi: 120, step: 10, unit: "°" },
    ]);
    game.menu.setRow("output_res", { value: 1, locked: "" });
    game.menu.setRow("vsync", { value: 1, locked: "Nicht auf diesem PC." });
    game.menu.setRow("fov", { value: 90 });
    await reread(game);
    assert.ok(shows(game, "Resolution and upscaling"), "the layout's heading over its row");
    const res = input(game, "output_res");
    assert.deepEqual(res.props.options, ["Nativ", "1080p", "4K"]);
    assert.equal(res.value, 1);
    assert.equal(res.props.help, "Die Größe.");
    const vsync = input(game, "vsync");
    assert.equal(vsync.props.selected, true);
    assert.equal(vsync.props.disabled, true, "locked: why in its help");
    assert.equal(vsync.props.help, "Nicht auf diesem PC.");
    const fov = input(game, "fov");
    assert.equal(fov.kind, "Slider", "its texts are its numbers and the unit its declaration gives");
    assert.equal(fov.props.unit, "°");
    assert.equal(fov.value, 90);
  },

  "the player's changes go back to the renderer by key": async (game: Game, assert: Assert) => {
    await started(game, [
      { page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "graphics", kind: "toggle", key: "vsync", label: "VSync", opens: "" },
      { page: "graphics", kind: "choice", key: "aa", label: "AA", opens: "", lo: 0, hi: 2, choices: ["Off", "FXAA", "TAA"] },
      { page: "graphics", kind: "button", key: "apply", label: "Apply", opens: "" },
      { page: "graphics", kind: "text", key: "custom_res", label: "Custom size", opens: "" },
    ]);
    game.ui.activate(input(game, "vsync"));
    game.ui.change(input(game, "aa"), 2);
    game.ui.activate(input(game, "apply"));
    game.ui.submit(input(game, "custom_res"), "1600x900");
    await game.frames(2);
    // (each by its key and in the player's order; a text set and a press in one frame reach the renderer as the
    //  service hands them over, the sets first: their order between them is no promise)
    const asked = game.menu.asked as string[];
    assert.deepEqual(asked.filter((a) => a.startsWith("set ")), ["set vsync 1", "set aa 2", "set custom_res 1600x900"]);
    assert.deepEqual(asked.filter((a) => a.startsWith("press ")), ["press apply"]);
    assert.equal(asked.length, 4, "nothing else");
  },

  "a declaration's texts are shown in the menu's language": async (game: Game, assert: Assert) => {
    game.menu.setLang("fr");
    await started(game, [
      { page: "gameplay", kind: "button", key: "quit", label: "Quit", opens: "", confirm: "Quit the game?" },
    ]);
    await showTabOf(game, "gameplay");
    assert.ok(shows(game, "Quitter"), `a label by its key, its English text (strings/fr.json): ${JSON.stringify(texts(game))}`);
    game.menu.setLang("en");
    await reread(game);
  },

  "About lists the credits, and a vendor's mark only while its upscaler is in use": async (game: Game, assert: Assert) => {
    await started(game, [
      { page: "", kind: "tab", key: "debug", label: "Debug", opens: "" },
      { page: "debug", kind: "toggle", key: "frame_pacing", label: "Frame pacing", opens: "" },
      { page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "graphics", kind: "choice", key: "dlss", label: "Upscaler", opens: "", lo: 0, hi: 8 },
    ]);
    // (the renderer's upscaler by its id: the Upscaler row's text, in any language or wording, says nothing)
    game.menu.setRow("dlss", { value: 3 });
    game.menu.upscaler("fsr");
    await showTab(game, TABS.findIndex((t) => t.key === "debug"));
    await press(game, "@about");
    assert.ok(shows(game, "Credits"), "the credits");
    assert.ok(shows(game, "QuickJS-ng: MIT. https://github.com/quickjs-ng/quickjs"), "a part with its licence");
    assert.ok(shows(game, /^AMD FidelityFX Super Resolution/), "FSR's mark");
    assert.ok(!shows(game, /^NVIDIA DLSS\./), "no other vendor's");
    for (const [id, mark] of [["dlss", /^NVIDIA DLSS\./], ["xess", /^Intel XeSS\./]] as const) {
      game.menu.upscaler(id);
      await press(game, "@back");
      await press(game, "@about");
      assert.ok(shows(game, mark), id + "'s mark");
      assert.ok(!shows(game, /^AMD FidelityFX Super Resolution/), "not FSR's while " + id + " runs");   // (not the SDK's credit)
    }
    game.menu.upscaler(null);
    await press(game, "@back");
    await press(game, "@about");
    assert.ok(!shows(game, "Upscaler"), "no upscaler: no mark");
  },

  "a row with a question asks it first, and only a yes acts": async (game: Game, assert: Assert) => {
    await started(game, [
      { page: "", kind: "tab", key: "gameplay", label: "Gameplay", opens: "" },
      { page: "gameplay", kind: "button", key: "quit", label: "Quit", opens: "", confirm: "Quit the game?" },
      { page: "gameplay", kind: "button", key: "reset", label: "Reset", opens: "", confirm: "Reset them?" },
    ]);
    await showTabOf(game, "gameplay");
    await press(game, "quit");
    assert.ok(shows(game, "Quit"), "its title");
    assert.ok(shows(game, "Quit the game?"));
    assert.equal(input(game, "@no").props.autoFocus, true, "Cancel is chosen first");
    await press(game, "@no");
    assert.deepEqual(game.menu.asked, []);
    await press(game, "reset");
    await press(game, "@yes");
    await press(game, "quit");
    await press(game, "@yes");
    assert.deepEqual(game.menu.asked, ["press reset", "press quit"]);
  },

  "Sprint's Toggle cell says what its toggle does": async (game: Game, assert: Assert) => {
    await started(game, [
      { page: "controls_page", section: "bindings", kind: "binding", key: "bind_sprint", label: "Sprint", opens: "" },
      { page: "controls_page", section: "bindings", kind: "binding", key: "bind_a", label: "A", opens: "" },
    ]);
    game.menu.setBinding("bind_sprint", { pad: [-1, -1], keys: [0, 0] });
    game.menu.setBinding("bind_a", { pad: [0, 1], keys: [0x20, 0] });
    await showTabOf(game, "controls");
    await press(game, "controls_page");
    await reread(game);
    assert.ok(String(input(game, "bind_sprint:toggle").props.help ?? "").startsWith("Toggle for Sprint: On, a press"),
      "its help, in English");
    assert.equal(input(game, "bind_a:toggle").props.help, undefined, "another binding's toggle: none of its own");
  },

  "a binding is a line of its inputs, and an input another control uses is asked first": async (game: Game, assert: Assert) => {
    await started(game, [
      { page: "", kind: "tab", key: "controls", label: "Controls", opens: "" },
      { page: "controls_page", section: "bindings", kind: "binding", key: "bind_a", label: "A", opens: "" },
    ]);
    // (the bindings are on the Controls page, its link on the Controls tab)
    await showTabOf(game, "controls");
    await press(game, "controls_page");
    // (the host's inputs: A on the bottom and right buttons, Space; Crouch... B on F7)
    game.menu.setBinding("bind_a", { pad: [0, 1], keys: [0x20, 0] });
    game.menu.setBinding("bind_b", { pad: [-1, -1], keys: [0x76, 0] });
    await reread(game);
    assert.deepEqual(drawnKeys(game).filter((k) => k.startsWith("bind_a")), ["bind_a:pad0", "bind_a:pad1",
      "bind_a:key2", "bind_a:key3", "bind_a:toggle", "bind_a:reset"], `the binding's inputs: ${JSON.stringify(drawnKeys(game))} ${JSON.stringify(texts(game))}`);
    assert.equal(input(game, "bind_a:pad1").props.options.length, 21, "every gamepad input");
    assert.equal(input(game, "bind_a:pad1").props.options[1], "Right button", "named by its place");
    assert.equal(input(game, "bind_a:pad1").value, 1, `pad1: ${JSON.stringify(input(game, "bind_a:pad0").value)}, ${JSON.stringify(input(game, "bind_a:pad1").value)}`);
    assert.equal(input(game, "bind_a:key2").value, "Space");
    assert.equal(input(game, "bind_a:toggle").props.selected, undefined, "its toggle off");
    assert.equal(input(game, "bind_a:reset").props.disabled, true, "its defaults");
    game.ui.change(input(game, "bind_a:pad0"), 2);
    await game.frames(2);
    game.ui.change(input(game, "bind_a:key3"), "F7");
    await game.frames(2);
    assert.ok(shows(game, "F7 is used by B."));
    assert.equal(input(game, "@yes").props.autoFocus, true, "Rebind is chosen first");
    await press(game, "@yes");
    game.menu.setBinding("bind_a", { pad: [2, 1], keys: [0x20, 0x76], isDefault: false });
    await reread(game);
    await press(game, "bind_a:reset");
    // (the inputs bound through the host itself, never a set; Reset the renderer's button)
    assert.deepEqual(game.menu.asked, ["press bind_a"]);
  },

  "a confirm has the menu's own words for its row, else the row's label and verb": async (game: Game, assert: Assert) => {
    void game;
    const d = (key: string, kind: string, verb = "") => ({ key, kind, label: key, verb, confirm: "Sure?" }) as any;
    const tr = (e: string) => `<${e}>`;
    const reset = askingOf(d("bindings_reset", "button"), { kind: "press" }, tr);
    assert.deepEqual([reset.title, reset.yes, reset.question], ["<Reset bindings?>", "<Reset>", "Sure?"]);
    const one = askingOf(d("bind_jump", "binding"), { kind: "press" }, tr);
    assert.deepEqual([one.title, one.yes], ["<Reset bindings?>", "<Reset>"], "a binding's Reset: the grid's words");
    const other = askingOf(d("debug_tools", "toggle", "Enable"), { kind: "set", value: 1 }, tr);
    assert.deepEqual([other.title, other.yes], ["debug_tools", "Enable"], "its label, then its verb");
    const swap = swapOf(d("bind_jump", "binding"), "F7 is used by Crouch.", 3, "F7", tr);
    assert.deepEqual([swap.title, swap.yes, swap.yesDefault], ["<Binding already in use>", "<Rebind>", true]);
  },

  "the Output resolution's keep-changes countdown is the game's own, over everything, its seconds counting down": async (
    game: Game, assert: Assert) => {
    await started(game, [{ page: "graphics", kind: "choice", key: "output_res", label: "Output resolution", opens: "",
      choices: ["Game's (2048x1152)"], choicesFrom: "outputSizes", codec: "size" }]);
    // (a change to 1024x576 from the 1280x720 the game started at: previewed first)
    game.menu.caps({ sizes: [[1024, 576]] }).preview({ take: true, seconds: -1, keep: true });
    await reread(game);
    game.ui.change(input(game, "output_res"), 1);
    await game.frames(2);
    game.menu.preview({ take: true, seconds: 9, keep: true });
    await game.frames(3);   // (a new generation: the declarations read, laid out, then the rows)
    assert.ok(shows(game, "Keep changes?"), "its title");
    assert.ok(shows(game, "Restoring in 9 seconds."), "the seconds left");
    assert.equal(input(game, "@no").props.autoFocus, true, "going back is chosen first");
    assert.equal(drawnKeys(game).includes("output_res"), false, "over the page");
    game.menu.preview({ take: true, seconds: 8, keep: true });
    await game.frames(3);
    assert.ok(shows(game, "Restoring in 8 seconds."), "a second later");
    game.menu.setLang("fr");
    await reread(game);
    assert.ok(shows(game, "Rétablissement dans 8 secondes."), `in the menu's language: ${JSON.stringify(texts(game))}`);
    game.menu.setLang("en");
    await reread(game);   // (a language changed: the menu's texts made again, a frame of their own)
    await press(game, "@yes");
    await game.frames(2);
    // (the size set when it was chosen, its preview the game's; Yes keeps it)
    assert.deepEqual(game.menu.asked, ["set output_res 1", "preview keep"], "Yes keeps it: the size set first");
    assert.ok(drawnKeys(game).includes("output_res"), "answered: the page again");
  },

  "the restart question is the menu's own: the settings it applies, Later or Restart Now": async (game: Game,
    assert: Assert) => {
    await started(game, [{ page: "graphics", kind: "choice", key: "gpu_device", label: "GPU", opens: "" }]);
    // (the game's list: each its row's label, the mods theirs)
    game.menu.status({ question: "restart", restart: ["gpu_device", "mods"] });
    await game.frames(1);
    await reread(game);
    assert.ok(shows(game, "Restart Needed"), "its title");
    assert.ok(shows(game, "Restart to apply GPU and the mods?"), "the settings it applies");
    assert.ok(shows(game, "Progress since your last save is lost."));
    assert.equal(game.ui.text(input(game, "@no")), "Later");
    assert.equal(game.ui.text(input(game, "@yes")), "Restart Now");
    await press(game, "@no");
    assert.deepEqual(game.menu.asked, ["close"], "Later: the menu closes");
  },

  "the restart question opens on Restart Now: Enter restarts, as the renderer's question did": async (game: Game,
    assert: Assert) => {
    await started(game, [{ page: "graphics", kind: "choice", key: "gpu_device", label: "GPU", opens: "" }]);
    game.menu.status({ question: "restart", restart: ["gpu_device"] });
    await game.frames(1);
    await reread(game);
    assert.equal(input(game, "@yes").props.autoFocus, true, "Restart Now is chosen first");
    assert.notEqual(input(game, "@no").props.autoFocus, true, "not Later");
    game.ui.nav("confirm");
    await game.frames(2);
    assert.ok(!game.menu.asked.includes("close"), `Enter is Restart Now, not Later: ${JSON.stringify(game.menu.asked)}`);
  },

  "Tune puts a slider's row alone in a strip over the live game": async (game: Game, assert: Assert) => {
    await started(game, [
      { page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "graphics", kind: "slider", key: "sharpness", label: "Sharpness", opens: "", lo: 0, hi: 10 },
    ]);
    await press(game, "@close:sharpness");
    const w = game.ui.tree().find((r: any) => r.surface === "window" && !r.closed);
    assert.ok(w, "the tune window");
    assert.equal(w.node.props.dock, "bottom");
    assert.equal(w.node.props.passInput, true);
    game.ui.change(game.ui.find({ kind: "Slider" }, { within: { ...w.node, mod: w.mod } }), 7);
    await game.frames(2);
    assert.deepEqual(game.menu.asked, ["set sharpness 7"]);
  },

  "a page switched to again reads no declarations until they change": async (game: Game,
    assert: Assert) => {
    const decls = [
      { page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "graphics", kind: "toggle", key: "vsync", label: "VSync", opens: "" },
      { page: "", kind: "tab", key: "audio", label: "Audio", opens: "" },
      { page: "audio", kind: "toggle", key: "mute_in_background", label: "Mute in background", opens: "" },
    ];
    await started(game, decls);
    const switchTo = async (key: string) => {
      const before = game.menu.reads;
      game.ui.change(game.ui.find({ kind: "Tabs" }), TABS.findIndex((t) => t.key === key));
      await drawn(game);
      const after = game.menu.reads;
      return { decls: after.decls - before.decls, rows: after.rows - before.rows };
    };
    const first = await switchTo("audio");
    assert.equal(first.decls, 1, "the Audio tab's declarations read when it is first shown");
    assert.ok(drawnKeys(game).includes("mute_in_background"), "the Audio tab drawn");
    await switchTo("graphics");
    // (shown again: its declarations and rows as kept by the store, the rows' changes pushed by the game: nothing read,
    //  and drawn in the first frame)
    const before = game.menu.reads;
    game.ui.change(game.ui.find({ kind: "Tabs" }), TABS.findIndex((t) => t.key === "audio"));
    await game.frames(1);
    assert.ok(drawnKeys(game).includes("mute_in_background"), "the Audio tab drawn again in the first frame");
    await drawn(game);
    assert.equal(game.menu.reads.decls - before.decls, 0, "shown again: its declarations as laid out before");
    assert.ok(game.menu.reads.rows - before.rows <= 1, "shown again: one row read at most (the renderer told the page)");
    // (a row of a tab not shown changed meanwhile: pushed, so drawn as it is now with no read)
    await switchTo("graphics");
    game.menu.setRow("mute_in_background", { value: 1 });
    await reread(game);
    const pushed = await switchTo("audio");
    assert.equal(pushed.decls, 0, "a row changed while its tab was hidden: no declarations read");
    assert.ok(pushed.rows <= 1, "and one row at most (the renderer told the page)");
    assert.equal(input(game, "mute_in_background").props.selected, true, "drawn with its new value");
    // (the declarations changed: their generation moved on, the page read and laid out again)
    game.menu.declare([...decls, { page: "audio", kind: "toggle", key: "audio_output", label: "Audio output", opens: "" }]);
    await switchTo("graphics");
    const changed = await switchTo("audio");
    assert.equal(changed.decls, 1, `a new generation: read again: ${JSON.stringify(changed)}`);
    assert.ok(changed.rows > 0, "a new generation: its rows read again");
    assert.ok(drawnKeys(game).includes("audio_output"), "the new row drawn");
  },

  "the renderer is told the page shown at each switch back and each open, its rows kept": async (game: Game,
    assert: Assert) => {
    await started(game, [
      { page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "graphics", kind: "toggle", key: "vsync", label: "VSync", opens: "" },
      { page: "", kind: "tab", key: "audio", label: "Audio", opens: "" },
      { page: "audio", kind: "toggle", key: "mute_in_background", label: "Mute in background", opens: "" },
    ]);
    const last = () => (game.menu.pagesTold as string[]).at(-1);
    await showTabOf(game, "audio");
    assert.equal(last(), "audio", "Audio first shown: told");
    await showTabOf(game, "graphics");
    assert.equal(last(), "graphics", "Graphics again: told");
    await showTabOf(game, "audio");
    assert.equal(last(), "audio", "back to Audio, its rows kept: told Audio");
    const before = (game.menu.pagesTold as string[]).length;
    game.menu.open(false);
    await game.frames(2);
    game.menu.open(true);
    game.ui.host(MENU);
    await drawn(game);
    assert.ok((game.menu.pagesTold as string[]).length > before, "opened again: the page told again");
    assert.equal(last(), "audio", "opened again on Audio: told");
  },

  "nothing is read while the menu is closed": async (game: Game, assert: Assert) => {
    game.menu.declare([{ page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "graphics", kind: "toggle", key: "vsync", label: "VSync", opens: "" }]).open(false);
    await game.frames(2);
    const closed = game.menu.reads;
    game.menu.setRow("vsync", { value: 1 });
    await game.frames(3);
    assert.deepEqual(game.menu.reads, closed, "closed: nothing read");
    game.menu.open(true);
    game.ui.host(MENU);
    await game.frames(4);   // (the declarations read, laid out, the rows read, drawn)
    assert.equal(input(game, "vsync").props.selected, true, "open: read again");
  },

  "closed, the menu reads nothing a frame; open, a frame with no change draws no line again": async (game: Game,
    assert: Assert) => {
    game.menu.declare([
      { page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "graphics", kind: "slider", key: "scale", label: "Scale", opens: "", lo: 0, hi: 4, step: 1 },
      { page: "graphics", kind: "slider", key: "sharp", label: "Sharpness", opens: "", lo: 0, hi: 4, step: 1 },
    ]).open(false);
    await game.frames(10);
    const closed = game.menu.reads;
    await game.frames(10);
    assert.deepEqual(game.menu.reads, closed, "closed: no read at all");
    assert.equal(closed.decls, 0, `the declarations are read when the menu opens, not at the start: ${JSON.stringify(closed)}`);
    game.menu.open(true);
    await game.frames(4);   // (as above: the open's reads all done before the idle frames)
    const open = game.menu.reads;
    await game.frames(10);
    const steady = game.menu.reads;
    assert.equal(steady.decls, open.decls, "the declarations once a generation");
    assert.equal(steady.texts, open.texts, "no row drawn again while nothing changed");
    assert.equal(steady.rows, open.rows, "an idle frame reads no row");
    // (a row changed is drawn again with its value; its value texts are not a measure of that: a slider's are asked
    // once a generation, all its values together, so a value changed asks none again)
    game.menu.setRow("sharp", { value: 1, shown: true });
    await reread(game);
    assert.equal(input(game, "sharp").value, 1, "the changed row drawn again");
    game.menu.setRow("scale", { value: 1, shown: true }).setRow("sharp", { value: 3, shown: true });
    await reread(game);
    assert.deepEqual([input(game, "scale").value, input(game, "sharp").value], [1, 3], "two rows changed: both drawn again");
  },

  "an open menu nothing changes makes no read and no UI op a frame; a re-read that finds the rows as they were neither": async (
    game: Game, assert: Assert) => {
    await started(game, [
      { page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "", kind: "question", key: "@ask", label: "Restart Needed", opens: "", lo: 0, hi: 1 },
      { page: "graphics", kind: "toggle", key: "vsync", label: "VSync", opens: "" },
      { page: "graphics", kind: "slider", key: "scale", label: "Scale", opens: "", lo: 0, hi: 2, step: 1 },
    ]);
    await game.frames(2, { dt: 0 });
    const reads = game.menu.reads;
    const commits = game.ui.commits;
    await game.frames(30, { dt: 0 });
    assert.deepEqual(game.menu.reads, reads, "idle: no read of the renderer");
    assert.equal(game.ui.commits, commits, "idle: no UI batch");
    // (frames pass with the rows as they were: nothing is pushed, the menu hears nothing)
    await reread(game);
    assert.deepEqual(game.menu.reads, reads, "frames passed, the rows as they were: no read");
    assert.equal(game.ui.commits, commits, "the rows as they were: nothing drawn again");
  },

  "a value the renderer changed draws its row's line again, and only it": async (game: Game, assert: Assert) => {
    await started(game, [
      { page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "graphics", kind: "toggle", key: "vsync", label: "VSync", opens: "" },
      { page: "graphics", kind: "toggle", key: "hdr", label: "HDR", opens: "" },
      { page: "graphics", kind: "slider", key: "scale", label: "Scale", opens: "", lo: 0, hi: 2, step: 1 },
    ]);
    await game.frames(2, { dt: 0 });
    const commits = game.ui.commits;
    game.menu.setRow("hdr", { value: 1 });
    await reread(game);
    assert.equal(game.ui.commits, commits + 1, "one UI batch");
    assert.equal(input(game, "hdr").props.selected, true, "the row drawn with its value");
    // (every op of the batch is on the changed row's input or under it)
    const row = input(game, "hdr");
    const under = new Set<number>();
    const walk = (n: Node) => { under.add(n.id); for (const c of n.children ?? []) walk(c); };
    walk(row);
    const ops = game.ui.lastBatch ?? [];
    assert.ok(ops.length > 0, "the batch changes something");
    for (const op of ops)
      assert.ok(op[0] === "style" || op[0] === "unstyle" || typeof op[1] !== "number" || under.has(op[1]), `${JSON.stringify(op)}: on the changed row alone`);
  },

  "the mic meter is drawn every frame from the renderer's status, alone: no row is read for it": async (game: Game,
    assert: Assert) => {
    await started(game, [
      { page: "audio", kind: "button", key: "test_microphone", label: "Test microphone", opens: "" },
      { page: "audio", kind: "toggle", key: "mute_in_background", label: "Mute in background", opens: "" },
    ]);
    await showTab(game, TABS.findIndex((t) => t.key === "audio"));
    await game.frames(2, { dt: 0 });
    for (const [f, level] of [10, 20, 30].entries()) {
      const reads = game.menu.reads.rows;
      const commits = game.ui.commits;
      game.menu.status({ micState: 1 | 2 | 8, micLevels: [level * 10, level * 10] });
      game.menu.setRow("mute_in_background", { value: f % 2 });   // (not live: not read in these frames)
      await game.frames(1, { dt: 0 });
      assert.equal(game.menu.reads.rows - reads, 0, `frame ${f + 1}: no row read`);
      const text = `Microphone level: Testing: ${level}% -> ${level}%`;
      assert.ok(shows(game, text), `frame ${f + 1}: the meter's new level drawn`);
      assert.equal(game.ui.commits, commits + 1, `frame ${f + 1}: one UI batch`);
      const label = game.ui.find(text);
      const line = page(game).find((n) => n.id === label.parent);
      const under = new Set<number>();
      const walk = (n: Node) => { under.add(n.id); for (const c of n.children ?? []) walk(c); };
      walk(line);
      // (the other row's change is pushed: its own line is drawn again too, and nothing else)
      const byId = new Map(page(game).map((n) => [n.id, n]));
      let other = input(game, "mute_in_background");
      while (other.parent !== line.parent && byId.has(other.parent)) other = byId.get(other.parent);
      walk(other);
      for (const op of game.ui.lastBatch ?? [])
        assert.ok(op[0] === "style" || op[0] === "unstyle" || typeof op[1] !== "number" || under.has(op[1]), `${JSON.stringify(op)}: on the meter's line or the changed row's alone`);
    }
    assert.equal(input(game, "mute_in_background").props.selected, undefined, "the other row as the game pushed it last (0)");
  },

  "a tab switched to keeps the page before whole for three frames, then is drawn whole": async (game: Game, assert: Assert) => {
    await started(game, [
      { page: "", kind: "tab", key: "graphics", label: "Graphics", opens: "" },
      { page: "graphics", kind: "toggle", key: "vsync", label: "VSync", opens: "" },
      { page: "graphics", kind: "toggle", key: "hdr", label: "HDR", opens: "" },
      { page: "", kind: "tab", key: "audio", label: "Audio", opens: "" },
      { page: "audio", kind: "slider", key: "volume", label: "Volume", opens: "", lo: 0, hi: 2, step: 1 },
      { page: "audio", kind: "toggle", key: "mute_in_background", label: "Mute in background", opens: "" },
    ]);
    const before = drawnKeys(game);
    assert.deepEqual(before, ["vsync", "hdr", "sim_turf_settings"]);
    // (the Controller speaker link goes after Audio output, which this test has not: at the top's end, where the
    //  layout's own lines come before the rows of the same order)
    const after = ["controller_speaker", "volume", "@close:volume", "mute_in_background"];
    game.ui.change(game.ui.find({ kind: "Tabs" }), 1);
    const seen: string[][] = [];
    for (let f = 0; f < 5; f++) {
      await game.frames(1, { dt: 0 });
      seen.push(drawnKeys(game));
    }
    for (const [f, keys] of seen.entries())
      assert.ok(JSON.stringify(keys) === JSON.stringify(before) || JSON.stringify(keys) === JSON.stringify(after),
        `frame ${f + 1}: one page whole, the one before or the new one: ${JSON.stringify(keys)}`);
    const first = seen.findIndex((k) => JSON.stringify(k) === JSON.stringify(after));
    // (its declarations read in a frame of their own, its rows at the next, and drawn at the one after)
    assert.ok(first >= 0 && first <= 3, `the new page whole by the fourth frame (frames: ${JSON.stringify(seen)})`);
    assert.ok(seen.slice(first).every((k) => JSON.stringify(k) === JSON.stringify(after)), "and the page before never again");
  },

};
