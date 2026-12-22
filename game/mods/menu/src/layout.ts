// The Insert menu's layout, the menu mod's own: its tabs, the pages their links open, and on each its headings in
// order, its links to pages and its own lines. No row is named here: each goes where its setting's declaration's
// `place` says (game/mods/<area>/mod.toml for Longshot's own rows, any mod's the same way), laid out by view.ts
// laidOut. A link or line here is placed as a row is: in the section of the heading before it (the page's top before
// the first), after or before a row or link of its page, by its order. Two lines are the menu's own: the Microphone
// level meter (the renderer's status), the empty Play recording page's line, and on the Bindings page the mods' keybinds
// and the keys that always do one thing.
// Pure data: view.ts reads it, the tests check it.

/** Where a link or one of the menu's own lines goes, as a row's place says it: after or before a row or link of its
 *  page, else at its section's end; several at one anchor or section end by their order (lower first, 0 not given). */
interface Placed {
  readonly after?: string;
  readonly before?: string;
  readonly order?: number;
}

/** One line of a page the menu makes itself: a heading (a section starts), a link to a page, or one of its own lines. */
export type Entry =
  | { readonly heading: string; readonly label: string }
  | Placed & { readonly link: string; readonly opens: string; readonly label: string; readonly help?: string;
      /** A row's key: the link shows only while that row is shown and on (DLSS 5 settings, while DLSS 5 is). */
      readonly shownWith?: string;
      /** A row's key: the link shows that row's value (while it is not locked). */
      readonly value?: string;
      /** A page of the layout: the link shows how many of its rows are on, of how many ("3 / 11"). */
      readonly count?: string;
      /** With shownWith: the link shows while that row is shown, whatever its value (Ray tracing settings, while the
       *  Ray tracing row is: the GPU can trace rays) */
      readonly whateverValue?: boolean;
      /** A mod's id: the link shows only while that mod runs (Progress and Collectibles, the pages system/debug-progress
       *  draws: off in the Mods tab, or stopped, they are gone, and a page of theirs open shows that it is) */
      readonly withMod?: string }
  | Placed & { readonly own: "microphone_level" | "no_recordings" | "mod_bindings" | "fixed_keys" };

/** A tab of the strip, or a page a link opens: its id, its title (a key in English), its own lines. */
export interface Panel {
  readonly key: string;
  readonly label: string;
  readonly entries: readonly Entry[];
  /** Its rows drawn as the kit's Checklist: what Link has, a row each (the inventory's pages). */
  readonly checklist?: boolean;
  /** A page that holds a tab's section: the rows whose place names that tab and section are laid out on this page, and
   *  the rows placed after or before one of them (view.ts laidOut). A row's place stays as its mod declares it. */
  readonly from?: { readonly tab: string; readonly section: string };
  /** A page a system mod draws: the name of the menu's slot it fills, under the page's title (the Cheats' Progress and
   *  Collectibles, system/debug-progress). */
  readonly slot?: string;
  /** The mod that fills `slot`, when it opens pages of its own in it (a part of the story): it tells the menu each
   *  one's title as its event `slotPage` ({ slot, title }; null: back at its top), which the header shows; the header's
   *  Back (and the Back key) then asks it to go up a page, as the menu's event `slotBack` ({ slot }), and leaves the
   *  page only from its top. */
  readonly filler?: string;
}

/** The tabs, in the strip's order (the Mods tab's body is system/mods-tab's slot). */
export const TABS: readonly Panel[] = [
  // (what the screen shows and how: the window and HDR, the output size and the latency, the frames made, the CRT
  //  filter and colour vision; the menu's first tab)
  { key: "display", label: "Display", entries: [
    // (HDR at the Screen section's end; its tuning rows on a page, its link shown while HDR is on)
    { heading: "screen", label: "Screen" },
    { link: "hdr_custom", opens: "hdr_custom", label: "Customize HDR", after: "hdr", shownWith: "hdr",
      help: "HDR's paper white, peak brightness, contrast and tone mapper." },
    { heading: "output", label: "Output" },
    { heading: "framegen", label: "Frame generation" },
    { heading: "crt", label: "CRT filter" },
    // (brightness, contrast, saturation, gamma and ReShade presets)
    { heading: "picture", label: "Picture" },
    { heading: "accessibility", label: "Accessibility" },
  ] },
  // (how the 3D is drawn: Global's rows for the whole game (the preset, the profile, the frame rate cap, the FPS
  //  counter), then the upscaler, DLSS 5 (shown only where it runs), the detail, the graphics card and the headset)
  { key: "graphics", label: "Graphics", entries: [
    { heading: "global", label: "Global" },
    // (the FPS counter's place and size and its Dev level's lines on a page, its link shown while the counter is on)
    { link: "fps_details", opens: "fps_details", label: "Customize FPS Counter", after: "fps_counter",
      shownWith: "fps_counter",
      help: "The FPS counter's position and size, which lines its Dev level shows, and whether the version and hardware show at every level." },
    { heading: "resolution", label: "Upscaling" },
    { heading: "neural", label: "Neural Rendering" },
    { link: "dlss5_settings", opens: "dlss5_settings", label: "DLSS 5 settings", shownWith: "dlss5", after: "dlss5",
      value: "dlss5_preset",
      help: "[EXPERIMENTAL] Opens the DLSS 5 page: the DLSS 5 preset, model resolution, detail and colour strength, style, the model's strengths, the skin mask, the highlight guard and, on an RTX 50 card with both files, the DLSS 5 model." },
    // (Ray tracing and its page first, then texture filtering and the shadows, the grass, the turf and fog pages, the
    //  tree shadows' smoothing last)
    { heading: "detail", label: "Detail" },
    { link: "ray_tracing_settings", opens: "ray_tracing_settings", label: "Ray tracing settings", after: "ray_tracing_preset",
      shownWith: "ray_tracing_preset", whateverValue: true,
      help: "[EXPERIMENTAL] Opens the Ray tracing settings page: ambient occlusion, sun and lamp shadows, global illumination, lantern lights and reflections, each set on its own." },
    { link: "sim_turf_settings", opens: "sim_turf_settings", label: "View Distance & Vegetation", after: "sun_shadow_bias",
      value: "view_distance_preset",
      help: "Adjust scenery, vegetation, grass and sun shadow distances." },
    { link: "fog_settings", opens: "fog_settings", label: "Volumetric Fog", after: "sim_turf_settings",
      help: "Opens the Volumetric Fog settings." },
    // (the graphics card and the headset)
    { heading: "more", label: "More graphics settings" },
    // (the Benchmark mod's rows: its settings, Run benchmark, Last results)
    { heading: "benchmark", label: "Benchmark" },
  ] },
  { key: "gameplay", label: "Gameplay", entries: [
    // (first, within a seasonal event's dates: that event's switch, system/seasonal-events's)
    // (where the HUD sits; its groups' own places and sizes on a page, its link shown from Middle 16:9 on)
    { heading: "hud", label: "HUD" },
    { link: "hud_custom", opens: "hud_custom", label: "Customize HUD Placement", after: "hud_layout", shownWith: "hud_layout",
      help: "Places and sizes the hearts and magic, the item buttons and the minimap one by one, and puts them back where they were." },
    // (the menu's own look and the languages)
    { heading: "interface", label: "Interface" },
    // (the game's own rows, each placed before or after Bug report)
    { heading: "general", label: "General" },
    { link: "discord_settings", opens: "discord_settings", label: "Discord status", before: "bug_report", order: 650,
      help: "Opens the Discord status page: the status's text, its picture and the picture's text, the Discord application it shows as, and whether other mods may set it. The Discord status mod's switch is its line on the Mods tab." },
    // (each event's switch and its own rows, all year)
    { link: "seasonal_events_page", opens: "seasonal_events_page", label: "Seasonal events", before: "bug_report", order: 660,
      help: "Opens the Seasonal events page: each event's switch and settings, under its name." },
    // (the Progress window's settings, under their own heading at the tab's end, as Controls groups its own)
    { heading: "progress", label: "Progress" },
  ] },
  { key: "audio", label: "Audio", entries: [
    { link: "controller_speaker", opens: "controller_speaker", label: "Controller speaker", after: "audio_output",
      help: "Plays Navi and other game sounds on a DualSense's own speaker, or on headphones in its jack: which sounds, and how loud. The controller must be on a USB cable, or on Bluetooth with DualSense HD Haptics on. It also works through a Pico 2 W dongle running DS5Dongle (awalol)." },
    { own: "microphone_level", after: "test_microphone" },
  ] },
  // (a section for each input a row changes: General what every way of playing shares, its first line the page of
  //  every binding; the keyboard's and the mouse's rows are one section)
  { key: "controls", label: "Controls", entries: [
    { heading: "general", label: "General" },
    { link: "controls_page", opens: "controls_page", label: "Bindings", value: "layout_preset",
      help: "Every key and controller button the game, the menu and your mods use, on one page: the layout preset, the button prompts, each control's key and button, the menu's shortcuts and your mods' keybinds." },
    { heading: "controller", label: "Controller" },
    { link: "motion", opens: "motion", label: "Motion", order: 100, value: "motion_controls",
      help: "Motion controls: aiming with the controller's gyroscope, its sensitivity and its inverts." },
    { heading: "keyboard_mouse", label: "Keyboard + Mouse" },
  ] },
  { key: "nfc", label: "NFC", entries: [] },
  { key: "mods", label: "Mods", entries: [] },
  { key: "debug", label: "Debug", entries: [
    // (the cheats on a page of their own, Debug's first line)
    { link: "cheats", opens: "cheats", label: "Cheats", value: "debug_tools" },
    // (the Developer workaround rows on a page of their own)
    { link: "developer", opens: "developer", label: "Developer",
      help: "Workarounds to try when a helper asks you to." },
    { heading: "input_recording", label: "Input recording" },
    { link: "play_recording", opens: "recordings", label: "Play recording", after: "record_input" },
  ] },
];

/** The pages the links open. */
export const PAGES: readonly Panel[] = [
  { key: "motion", label: "Motion", entries: [] },
  { key: "controller_speaker", label: "Controller speaker", entries: [] },
  { key: "fps_details", label: "Customize FPS Counter", entries: [] },
  { key: "dlss5_settings", label: "DLSS 5 settings", entries: [] },
  { key: "recordings", label: "Play recording", entries: [
    { own: "no_recordings", after: "last_recording" },
  ] },
  { key: "sim_turf_settings", label: "View Distance & Vegetation", entries: [
    { heading: "world", label: "World" },
    { heading: "vegetation", label: "Vegetation" },
    { heading: "simulated", label: "Simulated grass" },
    { heading: "sun", label: "Shadows" },
  ] },
  { key: "hdr_custom", label: "Customize HDR", entries: [] },
  { key: "hud_custom", label: "Customize HUD Placement", entries: [] },
  { key: "developer", label: "Developer", from: { tab: "debug", section: "developer" }, entries: [] },
  { key: "fog_settings", label: "Volumetric Fog", entries: [
    { heading: "fog_ground", label: "Ground fog" },
    { heading: "fog_sky", label: "Sky fog" },
  ] },
  { key: "ray_tracing_settings", label: "Ray tracing settings", entries: [] },
  { key: "discord_settings", label: "Discord status", entries: [] },
  // (system/seasonal-events's page: a heading an event: its switch, then its mod's own rows)
  { key: "seasonal_events_page", label: "Seasonal events", entries: [
    { heading: "christmas", label: "Christmas" },
    { heading: "christmas_editors", label: "Christmas editors" },
  ] },
  // (every binding on one page, a line each: its key and its button side by side, its … the rest of it (a second key
  //  and button, its Toggle, Clear, Reset: the binding's own page, main.tsx); the game's controls, then the menu's
  //  shortcuts (system mods' keybinds placed in "shortcuts"), the mods' keybinds, and the keys that are always the same)
  { key: "controls_page", label: "Bindings", entries: [
    { heading: "bindings", label: "Game" },
    { heading: "shortcuts", label: "Shortcuts" },
    { heading: "mod_bindings", label: "Mods" },
    { own: "mod_bindings" },
    { heading: "fixed_keys", label: "Always" },
    { own: "fixed_keys" },
  ] },
  // (the cheats grouped by what they act on, the inventory on pages of its own, one a category)
  { key: "cheats", label: "Cheats", entries: [
    { link: "inventory", opens: "inventory", label: "Inventory", after: "debug_tools", shownWith: "debug_tools",
      help: "What Link has: his equipment, items, masks, upgrades and quest things, each to give, take or count." },
    // (the story's parts and the collectibles, pages the system mod system/debug-progress draws in this menu's slots)
    { link: "debug_progress", opens: "debug_progress", label: "Progress", after: "inventory", shownWith: "debug_tools",
      withMod: "system/debug-progress",
      help: "Each part of the story and each side quest: done or not done at once, or a step, a switch, a chest at a time." },
    { link: "debug_collectibles", opens: "debug_collectibles", label: "Collectibles", after: "debug_progress", shownWith: "debug_tools",
      withMod: "system/debug-progress",
      help: "The Gold Skulltulas, pieces of heart and chests of each area, each found or not." },
    { heading: "link", label: "Link" },
    { heading: "movement", label: "Movement" },
    { heading: "world", label: "World" },
  ] },
  { key: "inventory", label: "Inventory", entries: [
    { link: "inv_equipment", opens: "inv_equipment", label: "Equipment", count: "inv_equipment" },
    { link: "inv_items", opens: "inv_items", label: "Items", count: "inv_items" },
    { link: "inv_masks", opens: "inv_masks", label: "Masks", count: "inv_masks" },
    { link: "inv_upgrades", opens: "inv_upgrades", label: "Upgrades", count: "inv_upgrades" },
    { link: "inv_quest", opens: "inv_quest", label: "Quest", count: "inv_quest" },
  ] },
  { key: "inv_equipment", label: "Equipment", checklist: true, entries: [
    { heading: "swords", label: "Swords" },
    { heading: "shields", label: "Shields" },
    { heading: "outfit", label: "Tunics and boots" },
  ] },
  { key: "inv_items", label: "Items", checklist: true, entries: [
    { heading: "ammunition", label: "Ammunition" },
    { heading: "tools", label: "Weapons and tools" },
    { heading: "magic", label: "Magic" },
  ] },
  { key: "inv_masks", label: "Masks", checklist: true, entries: [] },
  { key: "inv_upgrades", label: "Upgrades", checklist: true, entries: [] },
  { key: "inv_quest", label: "Quest", checklist: true, entries: [
    { heading: "stones_medallions", label: "Stones and medallions" },
    { heading: "songs", label: "Songs" },
    { heading: "other", label: "Other" },
  ] },
  { key: "debug_progress", label: "Progress", slot: "debug_progress", filler: "system/debug-progress", entries: [] },
  { key: "debug_collectibles", label: "Collectibles", slot: "debug_collectibles", entries: [] },
];

/** The picking buttons whose row shows the value of the choice they pick from, by the button's key: its page checks
 *  that value. */
export const PICK_VALUES: Readonly<Record<string, string>> = { set_time: "clock_hour" };

/** The menu's own lines' labels and help (keys in English). */
export const OWN = {
  microphone_level: { label: "Microphone level", help: "Shows microphone signal strength, not note recognition.\n\n"
    + "- First percentage: incoming peak before gain.\n"
    + "- Second percentage: peak after Microphone gain, also shown by the bar.\n\n"
    + "At 100% gain they match. Increasing gain also raises noise and can clip the signal." },
  mod_bindings: { label: "Your mods' keybinds",
    help: "Each mod's keys and buttons, the same as on its own page in the Mods tab: a change here is a change there." },
  fixed_keys: { label: "F1 or Select + Start: the menu. F11: full screen.",
    help: "These always do the same, whatever is bound above, so the menu can always be opened." },
  no_recordings: {
    label: "No recordings yet",
    help: "Record input, on the Debug tab, records what you do from Link's next update until you press it again (here too: "
      + "A or Enter starts one). The recordings are listed here, newest first, and kept in your folder, recordings.",
  },
} as const;
