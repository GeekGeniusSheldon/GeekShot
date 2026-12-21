// The menu's translations, strings/<lang>.json (keyed by the English): each translation keeps its text's printf
// conversions in order and its leading and trailing spaces (the menu joins pieces), and the texts of the rows below are
// translated in every table, a product's name kept. (That each key is a text the sources still say, and the Menu
// language row's list: repo-checks' menu_i18n.rs, which reads the renderer's and the crates' sources.)

import s_de from "../strings/de.json" with { type: "json" };
import s_es from "../strings/es.json" with { type: "json" };
import s_es_419 from "../strings/es-419.json" with { type: "json" };
import s_fr from "../strings/fr.json" with { type: "json" };
import s_it from "../strings/it.json" with { type: "json" };
import s_ja from "../strings/ja.json" with { type: "json" };
import s_ko from "../strings/ko.json" with { type: "json" };
import s_nl from "../strings/nl.json" with { type: "json" };
import s_pl from "../strings/pl.json" with { type: "json" };
import s_pt_BR from "../strings/pt-BR.json" with { type: "json" };
import s_ru from "../strings/ru.json" with { type: "json" };
import s_zh_Hans from "../strings/zh-Hans.json" with { type: "json" };
import s_zh_Hant from "../strings/zh-Hant.json" with { type: "json" };

type Game = any;
type Assert = any;

const TABLES: Record<string, Record<string, string>> = { "de": s_de, "es": s_es, "es-419": s_es_419, "fr": s_fr, "it": s_it, "ja": s_ja, "ko": s_ko, "nl": s_nl, "pl": s_pl, "pt-BR": s_pt_BR, "ru": s_ru, "zh-Hans": s_zh_Hans, "zh-Hant": s_zh_Hant } as any;

/** The printf conversions of s in order (as the menu reads them; not ' ': "80% suits" is a sign). */
function conversions(s: string): string[] {
  return s.match(/%[-+#0]*\d*(?:\.\d+)?[lhz]*[sducxgf%]/g) ?? [];
}

const RESHADE_STATUS = [
  "Waiting for the gameplay scene", "Preparing ReShade preset", "Ready for linear HDR gameplay",
  "Ready for SDR gameplay", "Use Expanded HDR for imported SDR presets.",
  "This preset requires active Native HDR", "Could not read the ReShade preset",
];

const RESHADE = [
  "ReShade preset", "User preset file", "Rescan ReShade presets", "Choose a preset",
  "Warm", "Cool", "User", "HDR Vibrance", "Depth View", "Depth Haze",
  "Native HDR supports built-in and LinearHDR presets. Use Expanded HDR for imported SDR presets.",
  "Copy INI files to reshade/presets and FX and FXH files to reshade/shaders, then rescan.",
  ...RESHADE_STATUS,
];

const SPEAKER_LAYOUT = ["Speaker layout", "5.1 when the selected/default output has 5.1 or more speakers at startup, else stereo."];

const SAVE_FAILURES = [
  "Couldn't save the game. Please try again.",
  "The game has disabled saving for now.",
  "Game progress was saved. Check the save list before trying again.",
  "Longshot couldn't confirm the save. The game may still finish saving.",
  "Saving is taking longer than expected. The game may still finish saving.",
  "Wait for the pause menu to open fully or return to the game, then try again.",
  "Couldn't find a safe autosave slot.",
];

const OUTPUT_DEVICE = [
  "Output device", "Where the game plays sound. Changes apply without restarting the game.",
  "Where the game plays sound. A change briefly restarts only the audio stream.",
  "Overridden by HOS_AUDIO_DEVICE", "Selected output", "Default", " (not connected)",
];

const MIC_EXPLANATION = "Shows microphone signal strength, not note recognition.\n\n" +
  "- First percentage: incoming peak before gain.\n" +
  "- Second percentage: peak after Microphone gain, also shown by the bar.\n\n" +
  "At 100% gain they match. Increasing gain also raises noise and can clip the signal.";
const MIC_GAIN_HELP = "Adjust capture for Longshot only; system volume is unchanged. Use the microphone test to see live levels " +
  "while adjusting gain. Changes apply to new samples.";
const MIC_TEST_HELP = "Start or stop microphone capture. No playback or audio files. You can adjust Microphone gain while testing. " +
  "Leaving Audio, closing the menu or selecting Off stops the test; the game can still use the mic.";
const MICROPHONE = [
  "Microphone gain", "Test microphone", MIC_GAIN_HELP, MIC_TEST_HELP, MIC_EXPLANATION,
  "Testing: %d%% -> %d%%", "Test stopped", "Microphone unavailable", "Waiting for samples", "Clipping",
  "Default fallback", " (Default fallback)", "Microphone Off", "Stop test", "Start test", "Unavailable",
];

const CUSTOM_OUTPUT = [
  "Custom output size",
  "An Output resolution of your own, typed as width x height: your monitor's size, such as 3440x1440, 2560x1080 or " +
  "2560x1600. Each side is rounded down to a multiple of 8; a size the Output resolution offers is chosen there. Empty: " +
  "none. Docked only. Applies after a restart.",
  "Type the width, an x, then the height: 3440x1440.",
  "Not a size the game can draw: at least 640x360, at most 7680x2160's pixels, from 5:4 to 48:9 in shape.",
  "None", "Cancel",   // (the field's empty word and the questions' Cancel, the menu mod's; the field has no Done)
];

/** (what the Frame generation rows and NVIDIA Reflex say while NVIDIA Streamline makes DLSS FG's frames, or could) */
const STREAMLINE = [
  "After a restart, NVIDIA Streamline makes DLSS FG's frames and shows them at even times. Until then, NVIDIA's NGX " +
  "makes them.",
  "NVIDIA Streamline runs until the game restarts, and no other maker can run beside it: until then no frames are " +
  "made. This choice applies after a restart.",
  "NVIDIA DLSS Frame Generation through NVIDIA Streamline: made from the Upscaler's depth and motion, and shown at " +
  "even times.",
  "With this Upscaler NVIDIA's NGX makes these frames, without NVIDIA Streamline's even pacing: choose NVIDIA DLSS " +
  "or DLAA for it.",
  "Frame generation (Streamline)",
  "Who makes the frames at 2x and up. NVIDIA DLSS Frame Generation needs a temporal Upscaler (DLSS, DLAA or FSR) for " +
  "the scene's depth and motion. Changes at once, or after a restart where NVIDIA Streamline makes the frames. " +
  "Where Streamline could make them, a restart brings it in.",
  "NVIDIA Streamline keeps Reflex on: Off is On here.",
  "NVIDIA Streamline keeps Reflex on: Off is On here. With this menu closed and V-Sync On or Auto, the frames shown " +
  "stay just under the display's refresh (116 FPS at 120 Hz).",
  "Through NVIDIA Streamline. With this menu closed and V-Sync On or Auto, the frames shown stay just under the " +
  "display's refresh (116 FPS at 120 Hz).",
  "Through NVIDIA Streamline: the driver paces the frames for less latency.",
  "Through NVIDIA Streamline, the GPU's clocks kept up. With this menu closed and V-Sync On or Auto, the frames shown " +
  "stay just under the display's refresh (116 FPS at 120 Hz).",
  "Through NVIDIA Streamline: the driver paces the frames for less latency, and the GPU's clocks are kept up.",
];

const COLOUR_VISION = ["Colour vision", "Protan (red-green)", "Deutan (red-green)", "Tritan (blue-yellow)",
  "Recolours the picture for red-green or blue-yellow colour vision deficiency. Changes apply immediately."];

/** (whole-string lookup needs the complete hint: dropping a stale entry is not a fix) */
const AUTOMATIC_PROMPTS_HINT = "Those of the first controller, from its type and name. XInput alone uses Xbox icons. With no " +
  "controller, it shows the keyboard's.";

/** (Sprint's help, sprint-walk's mod.toml; its Toggle's on its own page of the Bindings page's, rows.tsx TOGGLE_HELP) */
const SPRINT_HELP = "With Sprint On, press Shift or click the left stick while moving: Link runs without rolling, talking or " +
  "picking things up, until he stops or you press it again. To run only while it is held, turn off Sprint's " +
  "Toggle in Controls > Bindings. Turning Sprint on changes your controls: Shift moves " +
  "from B to Sprint (B goes to V) and the left stick's press from LS to Sprint. Turning it off puts them back. " +
  "Controls you rebound yourself are left alone; the same pages rebind Sprint.";
const SPRINT_TOGGLE_HELP = "Toggle for Sprint: On, a press of its key or button starts Sprint and the next ends it; Off, Link sprints " +
  "only while you hold it. A toggled sprint ends when Link stops, attacks, targets with ZL, uses an item, " +
  "talks, swims or climbs; a roll keeps it, and opening Insert, pausing or losing focus does not end it. On by " +
  "default.";

/** Every text of `texts` is in every table, and (when `changed`) translated to another text. */
function translated(assert: Assert, texts: string[], changed: boolean) {
  for (const [lang, table] of Object.entries(TABLES))
    for (const text of texts) {
      assert.ok(text in table, `${lang}: no translation of ${JSON.stringify(text)}`);
      if (changed)
        assert.ok(table[text] !== text, `${lang}: ${JSON.stringify(text)} is left in English`);
    }
}

export default {
  "thirteen tables": async (_game: Game, assert: Assert) => {
    assert.equal(Object.keys(TABLES).length, 13);
  },

  "the current hints are translated": async (_game: Game, assert: Assert) => {
    translated(assert, [AUTOMATIC_PROMPTS_HINT], false);
  },

  "the ReShade texts are translated": async (_game: Game, assert: Assert) => {
    translated(assert, RESHADE, false);
  },

  "the speaker layout, output device and custom output texts are translated": async (_game: Game, assert: Assert) => {
    translated(assert, [...SPEAKER_LAYOUT, ...OUTPUT_DEVICE, ...CUSTOM_OUTPUT], true);
  },

  "power-save failure messages are translated": async (_game: Game, assert: Assert) => {
    translated(assert, SAVE_FAILURES, true);
  },

  "the microphone test's texts are translated": async (_game: Game, assert: Assert) => {
    translated(assert, MICROPHONE, true);
    for (const [lang, t] of Object.entries(TABLES)) {
      // (the overview, the separate percentage bullets and the gain and clipping note, in every language)
      const e = t[MIC_EXPLANATION];
      assert.equal(e.split("\n\n").length - 1, 2, `${lang}: the explanation's paragraphs`);
      assert.equal(e.split("\n- ").length - 1, 2, `${lang}: the explanation's bullets`);
      assert.equal(e.split("\n").length, MIC_EXPLANATION.split("\n").length, `${lang}: the explanation's lines`);
      assert.deepEqual(conversions(t["Testing: %d%% -> %d%%"]), ["%d", "%%", "%d", "%%"], lang);
      assert.ok(t[MIC_TEST_HELP].includes(t["Microphone gain"]), `${lang}: the test's help names Microphone gain as its row`);
    }
  },

  "the Streamline texts are translated, the product's name kept": async (_game: Game, assert: Assert) => {
    translated(assert, STREAMLINE, true);
    for (const [lang, t] of Object.entries(TABLES)) {
      for (const text of STREAMLINE) {
        assert.ok(t[text].includes("Streamline"), `${lang}: ${JSON.stringify(text)}: a product's name is never translated`);
        if (text.includes("116 FPS at 120 Hz"))   // (the frame limit's example: its numbers kept)
          assert.ok(t[text].includes("116") && t[text].includes("120"), `${lang}: ${JSON.stringify(text)}`);
      }
      assert.ok(t["Frame generation (Streamline)"].includes(t["Frame generation"]), `${lang}: the restart's name keeps the row's`);
    }
  },

  "the custom output hint names the row as the table does": async (_game: Game, assert: Assert) => {
    for (const [lang, t] of Object.entries(TABLES)) {
      const hint = t["Your own size, from Custom output size below."];
      assert.ok(!hint.includes("Custom output size"), lang);
      assert.ok(hint.includes(t["Custom output size"]), lang);
    }
  },

  "Sprint's help names the row and its Toggle as the table does": async (_game: Game, assert: Assert) => {
    translated(assert, [SPRINT_HELP, SPRINT_TOGGLE_HELP], true);
    for (const [lang, t] of Object.entries(TABLES)) {
      // (the label the checkbox on Sprint's own page has: rows.tsx ControlPage)
      const toggle = `${t["Sprint"]}: ${t["Toggle"]}`;
      assert.ok(t[SPRINT_HELP].includes(toggle), `${lang}: ${JSON.stringify(toggle)}`);
      for (const text of [t[SPRINT_HELP], t[SPRINT_TOGGLE_HELP]]) {
        assert.ok(text.includes(t["Sprint"]), `${lang}: the row's name in ${JSON.stringify(text)}`);
        if (t["Sprint"] !== "Sprint")
          assert.ok(!/Sprint(?![a-z])/.test(text), `${lang}: the row's English name is left in ${JSON.stringify(text)}`);
      }
    }
  },

  "the colour vision modes are translated": async (_game: Game, assert: Assert) => {
    translated(assert, COLOUR_VISION, false);
  },

  "conversions and spaces are kept": async (_game: Game, assert: Assert) => {
    for (const [lang, t] of Object.entries(TABLES))
      for (const [en, text] of Object.entries(t)) {
        assert.ok(text, `${lang}: ${JSON.stringify(en)} has an empty translation`);
        assert.deepEqual(conversions(text), conversions(en), `${lang}: ${JSON.stringify(en)} and ${JSON.stringify(text)}`);
        const lead = (s: string) => s.slice(0, s.length - s.replace(/^ +/, "").length);
        const tail = (s: string) => s.slice(s.replace(/ +$/, "").length);
        assert.equal(lead(text), lead(en), `${lang}: the spaces before ${JSON.stringify(en)}`);
        assert.equal(tail(text), tail(en), `${lang}: the spaces after ${JSON.stringify(en)}`);
      }
  },
};
