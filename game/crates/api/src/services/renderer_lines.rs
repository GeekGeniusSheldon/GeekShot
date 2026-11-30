//! The renderer's rows' lines the game words from the renderer's state: HDR's "why SDR", Frame generation's
//! Auto with its maker, Frame generation by's "DLSS FG cannot run" and "paused", the NFC Scan row's, the weak laptop's
//! Applied, and the game's own upscaler's line with why DLSS, FSR 4 and XeSS are not offered. The renderer gives each
//! as a number (`LsRendererStatus`); its English is the old renderer rows', kept to the letter, so the menu mod's
//! strings files (keyed by English) translate it as they did.

use host_sys::settings_link::{
    FG_STREAMLINE, FG_STREAMLINE_RESTART, FG_UPSCALER_KEEPS_OUT, FG_WAITS_RESTART, LsCapabilities, LsRendererStatus,
    c_text,
};
use serde_json::{Value as J, json};

use super::settings_host::text_json;

/// A text with values (`{ key, vars }`).
fn with(key: &str, vars: Vec<J>) -> J {
    json!({ "key": key, "vars": vars })
}

/// `vk_framegen.h FgMaker`.
const FG_BUILT_IN: u8 = 1;
const FG_DLSS: u8 = 2;
const FG_FSR3: u8 = 3;
const FG_DLSS_PAUSED: u8 = 4;

/// `vk_dlss.h FgSkip`.
const FG_SKIP_OFF: u8 = 1;
const FG_SKIP_DEVICE: u8 = 2;
const FG_SKIP_START: u8 = 3;
const FG_SKIP_TOO_MANY: u8 = 4;
const FG_SKIP_INPUTS: u8 = 5;
const FG_SKIP_REFUSED: u8 = 6;
const FG_SKIP_NOT_BUILT: u8 = 7;
/// (`FG_SKIP_COUNT`: Frame generation's Auto, which DLSS FG does not make)
const FG_SKIP_AUTO: u8 = 8;
/// `LsRendererStatus.fg_unavailable`'s bit: `RX_VK_DLSS_FG=1` chooses DLSS FG for the run.
const FG_FORCED: u8 = 0x80;

/// HDR's line when the picture stays SDR (`vk_internal.h HdrSdrWhy`, 1 on).
const HDR_SDR: [&str; 4] = [
    "The picture stays SDR: the graphics driver offers no HDR output (no VK_EXT_swapchain_colorspace).",
    "The picture stays SDR: HDR is off for this display in Windows' display settings.",
    "The picture stays SDR: Windows has HDR on, but the graphics driver offers the game no HDR output. Reinstall the \
     driver with a clean install, then restart the PC (longshot.magicbean.dev/help).",
    "The picture stays SDR: the display offers no HDR output. Is HDR on in the display settings?",
];

/// Why DLSS does not run here (`vk_dlss.h DlssWhy`, 1 on).
const DLSS_WHY: [&str; 6] = [
    "DLSS and DLAA: not in this build (built without NVIDIA's DLSS SDK, see the readme).",
    "DLSS and DLAA: off for this run (RX_VK_DLSS=0).",
    "DLSS and DLAA: need an NVIDIA RTX GPU.",
    "DLSS and DLAA: need a newer NVIDIA driver.",
    "DLSS and DLAA: DLSS's runtime was not found (the game folder's ngx folder, see the readme).",
    "DLSS and DLAA: NVIDIA's NGX on Linux loads DLSS's runtime only from a folder named in ASCII (see the readme).",
];

const PAUSED: &str = "DLSS FG paused: the game's own menus, movies and loading screens draw no 3D to make frames from, so \
                      only the game's own frames show.";

/// NVIDIA Streamline's lines on Frame generation by (`vk_dlssg.h`): it starts before Vulkan, so starting or stopping it
/// takes a restart; where it runs it makes DLSS FG's frames and shows them at even times.
const SL_STARTS: &str = "After a restart, NVIDIA Streamline makes DLSS FG's frames and shows them at even times. Until then, NVIDIA's NGX \
     makes them.";
const SL_STOPS: &str = "NVIDIA Streamline runs until the game restarts, and no other maker can run beside it: until then \
                        no frames are made. This choice applies after a restart.";
const SL_MAKES: &str = "NVIDIA DLSS Frame Generation through NVIDIA Streamline: made from the Upscaler's depth and motion, \
                        and shown at even times.";
const SL_UPSCALER: &str = "With this Upscaler NVIDIA's NGX makes these frames, without NVIDIA Streamline's even pacing: \
                           choose NVIDIA DLSS or DLAA for it.";

/// Frame generation as it runs (`fg_running`) while a change of it waits for a restart (the replay's queue's priority
/// follows it), else `mode`, the row's value.
fn running(mode: i64, s: &LsRendererStatus) -> i64 {
    if s.fg_bits & FG_WAITS_RESTART != 0 { i64::from(s.fg_running) } else { mode }
}

/// HDR's line: on (`value` not 0) with the picture SDR, why; `None` otherwise (its choice's own line).
pub(super) fn hdr_hint(value: i64, s: &LsRendererStatus) -> Option<J> {
    let why = usize::from(s.hdr_sdr_why);
    (value != 0 && why != 0).then(|| text_json(HDR_SDR[why.clamp(1, HDR_SDR.len()) - 1]))
}

/// Frame generation's text at Auto (`mode` 1): who makes its frames now, `None` otherwise.
pub(super) fn framegen_text(mode: i64, s: &LsRendererStatus) -> Option<J> {
    (mode == 1 && running(mode, s) == 1)
        .then_some(match s.fg_maker {
            FG_FSR3 => Some("Auto (FSR 3.1 FG)"),
            FG_BUILT_IN => Some("Auto (Built-in FG)"),
            _ => None,
        })
        .flatten()
        .map(text_json)
}

/// Why DLSS FG does not make the frames (`FgSkip`, [`FG_SKIP_AUTO`] Frame generation's Auto).
fn skip_text(why: u8, most: u8) -> Option<J> {
    Some(text_json(match why {
        FG_SKIP_OFF => "DLSS Frame Generation is turned off for this run (RX_VK_DLSS_FG=0).",
        FG_SKIP_DEVICE => "NVIDIA DLSS does not run on this GPU.",
        FG_SKIP_START => {
            "NVIDIA's runtime did not start DLSS Frame Generation: it needs an RTX 40 or newer, and nvngx_dlssg.dll in \
             the game's ngx folder (the builder's NVIDIA DLSS tick)."
        }
        FG_SKIP_TOO_MANY => {
            return Some(with(
                "Its runtime makes %u made frames at most: a lower Frame generation, or a newer nvngx_dlssg.dll.",
                vec![json!(most.max(1))],
            ));
        }
        FG_SKIP_INPUTS => {
            "No picture from a temporal Upscaler to make them from: NVIDIA DLSS or DLAA, or AMD FSR, on the Upscaler \
             row. The game's own menus have none."
        }
        FG_SKIP_REFUSED => "NGX refused its frames.",
        FG_SKIP_NOT_BUILT => "This build has no NVIDIA DLSS (the builder's NVIDIA DLSS tick).",
        FG_SKIP_AUTO => "DLSS Frame Generation makes a fixed 2x and up, not Frame generation's Auto.",
        _ => return None,
    }))
}

/// Frame generation by's line at `by` (0 DLSS FG, 1 Built-in, 2 FSR 3.1) with Frame generation at `mode` (0 Off, 1
/// Auto, 2 Fixed): where DLSS FG cannot run this run, why; with `RX_VK_DLSS_FG=1`, that it chooses; at DLSS FG with
/// another making the frames now, why, or that it is paused. `None`: the choice's own line.
pub(super) fn framegen_by_hint(by: i64, mode: i64, s: &LsRendererStatus) -> Option<J> {
    let forced = s.fg_unavailable & FG_FORCED != 0;
    let cannot = s.fg_unavailable & !FG_FORCED;
    let streamline = s.fg_bits & FG_STREAMLINE != 0;
    if s.fg_bits & FG_STREAMLINE_RESTART != 0 {
        return Some(text_json(if streamline { SL_STOPS } else { SL_STARTS }));
    }
    if by == 1 && !forced {
        return None;
    }
    if cannot != 0 {
        let dlss = usize::from(s.dlss_why);
        let text = if cannot == FG_SKIP_DEVICE && (1..=DLSS_WHY.len()).contains(&dlss) {
            text_json(DLSS_WHY[dlss - 1])
        } else {
            skip_text(cannot, s.fg_most)?
        };
        return Some(with("DLSS FG cannot run: %s", vec![text]));
    }
    if forced {
        return Some(with("%s is set: it chooses for this run.", vec![json!("RX_VK_DLSS_FG=1")]));
    }
    if by != 0 {
        return None;
    }
    let running = running(mode, s);
    let maker = if running >= 1 { s.fg_maker } else { 0 };
    if maker == FG_DLSS_PAUSED {
        return Some(text_json(PAUSED));
    }
    if maker == FG_DLSS && streamline {
        return Some(text_json(SL_MAKES));
    }
    if maker == FG_DLSS && s.fg_bits & FG_UPSCALER_KEEPS_OUT != 0 {
        return Some(text_json(SL_UPSCALER));
    }
    if maker != FG_BUILT_IN && maker != FG_FSR3 {
        return None;
    }
    let why = if running == 1 { FG_SKIP_AUTO } else { s.fg_skip };
    Some(with("Not DLSS FG now: %s", vec![skip_text(why, s.fg_most)?]))
}

/// The rows whose restart the renderer says (`fg_bits`): Frame generation where the replay's queue's priority follows
/// it, Frame generation by where NVIDIA Streamline would start or stop (it does so before Vulkan).
pub(super) fn renderer_restarts(fg_bits: u8) -> impl Iterator<Item = &'static str> {
    [(FG_WAITS_RESTART, "frame_generation"), (FG_STREAMLINE_RESTART, "frame_generation_by")]
        .into_iter()
        .filter(move |(bit, _)| fg_bits & bit != 0)
        .map(|(_, key)| key)
}

/// Frame generation by's text at `by`: DLSS FG (Streamline) where NVIDIA Streamline makes DLSS FG's frames in this run
/// and DLSS FG is offered (chosen, or chosen by `RX_VK_DLSS_FG=1`); `None` otherwise (the choice's own). The FPS counter
/// says DLSS FG either way.
pub(super) fn framegen_by_text(by: i64, s: &LsRendererStatus) -> Option<J> {
    let forced = s.fg_unavailable & FG_FORCED != 0;
    let offered = s.fg_unavailable & !FG_FORCED == 0;
    (offered && (by == 0 || forced) && s.fg_bits & FG_STREAMLINE != 0).then(|| text_json("DLSS FG (Streamline)"))
}

/// NVIDIA Reflex's line at `v` while NVIDIA Streamline runs: its own Reflex runs in place of the renderer's, at least at
/// On (Off is On), and with Reflex's frame limit under V-Sync On and Auto while DLSS-G makes frames. The limit is said
/// for the menu closed (with it open DLSS-G is off). `None`: the choice's own line.
pub(super) fn reflex_hint(v: i64, s: &LsRendererStatus) -> Option<J> {
    const SL: [[&str; 2]; 3] = [
        [
            "NVIDIA Streamline keeps Reflex on: Off is On here.",
            "NVIDIA Streamline keeps Reflex on: Off is On here. With this menu closed and V-Sync On or Auto, the frames \
             shown stay just under the display's refresh (116 FPS at 120 Hz).",
        ],
        [
            "Through NVIDIA Streamline: the driver paces the frames for less latency.",
            "Through NVIDIA Streamline. With this menu closed and V-Sync On or Auto, the frames shown stay just under the \
             display's refresh (116 FPS at 120 Hz).",
        ],
        [
            "Through NVIDIA Streamline: the driver paces the frames for less latency, and the GPU's clocks are kept up.",
            "Through NVIDIA Streamline, the GPU's clocks kept up. With this menu closed and V-Sync On or Auto, the frames \
             shown stay just under the display's refresh (116 FPS at 120 Hz).",
        ],
    ];
    if s.fg_bits & FG_STREAMLINE == 0 {
        return None;
    }
    let k = usize::try_from(v.clamp(0, 2)).unwrap_or(0);
    Some(text_json(SL[k][usize::from(s.fg_maker == FG_DLSS)]))
}

/// The NFC Scan row's line: what the scan is doing, or did (`host/nn_nfp.c` SCAN_*); `None` before any.
pub(super) fn nfc_scan_hint(s: &LsRendererStatus) -> Option<J> {
    const LOOKING: &str = "Hold the tag to the controller: on the logo in the middle of a Switch 2 Pro Controller, for \
                           up to ten seconds.";
    Some(text_json(match s.nfc_scan {
        1 => LOOKING,
        2 => {
            return Some(with(
                "Saved as \"%s\": it is in the NFC tag row's list now. The launcher's NFC page renames it.",
                vec![json!(c_text(&s.nfc_scan_name))],
            ));
        }
        3 => "No tag was found in ten seconds. Hold it flat on the controller's logo and scan again.",
        4 => "That tag was read, but it is not a figure's tag: nothing was saved.",
        5 => "No Switch 2 Pro Controller over USB: plug it in, with Steam and any bridge program closed.",
        6 => "The tag could not be read, or its file could not be written. Scan again.",
        _ => return None,
    }))
}

/// Set up for a weak laptop's text once applied this run.
pub(super) fn laptop_text(s: &LsRendererStatus) -> Option<J> {
    (s.laptop_applied != 0).then(|| text_json("Applied"))
}

/// The Upscaler's line at the game's own network (`hint` its own): with why DLSS, FSR 4 and XeSS are not offered,
/// as the capabilities say them (`upscaler_why`, each `""` when offered or not in the build).
pub(super) fn game_upscaler_hint(hint: J, caps: &LsCapabilities) -> J {
    caps.upscaler_why()
        .iter()
        .filter(|w| !w.is_empty())
        .fold(hint, |line, why| with("%s %s", vec![line, text_json(why)]))
}

/// Threaded rendering's line while the environment chooses for the run (`RX_VK_ASYNC` the render thread, else
/// `RX_VK_RECORDER` the recorder; `set` says whether a variable is set), `None` otherwise (its choice's own line,
/// its declaration's hints).
pub(super) fn threaded_env_hint(set: impl Fn(&str) -> bool) -> Option<J> {
    ["RX_VK_ASYNC", "RX_VK_RECORDER"]
        .into_iter()
        .find(|k| set(k))
        .map(|k| with("%s is set: it chooses for this run.", vec![json!(k)]))
}

/// A toggle's line by its value (0 Off, 1 On), as the old renderer rows had them; `None` for a row with none.
pub(super) fn toggle_hint(key: &str, on: bool) -> Option<J> {
    let [off, on_line] = match key {
        "dynamic_resolution" => [
            "Fixed render resolution: choose a steady scale on the Render resolution slider below.",
            "Automatic: the game adjusts the 3D resolution dynamically to maintain frame rate.",
        ],
        "frame_pacing" => [
            "As soon as it is ready. Frame generation's fixed multipliers show each frame at its own time.",
            "At an even interval: less stutter, at up to one frame of delay. Frame generation's fixed multipliers show \
             each frame at its own time.",
        ],
        "controller_in_background" => [
            "Only while the game's window has the focus.",
            "Also behind other windows, for streaming or other apps. The keyboard and mouse still need the game's \
             window.",
        ],
        "invert_mouse_vertical" => ["", "Moving the mouse forward tilts the camera down."],
        "dlss_pre_bloom" => [
            "Off: DLAA smooths the finished picture, after the game's bloom and tone map.",
            "On: DLAA smooths the 3D before the game's bloom and tone map, so the glow is made from a smooth picture.",
        ],
        _ => return None,
    };
    let line = if on { on_line } else { off };
    (!line.is_empty()).then(|| text_json(line))
}

/// The Upscaler row's choices (its index): DLSS and DLAA.
const UP_DLSS: i64 = 1;
const UP_DLAA: i64 = 2;
const UP_FSR3: i64 = 3;
const UP_FSR4: i64 = 4;
const UP_FSR4_AA: i64 = 5;
const UP_OFF: i64 = 6;
const UP_XESS: i64 = 7;
const UP_XESS_AA: i64 = 8;

/// Sharpness's line: with DLSS or DLAA (`upscaler` the Upscaler row's index) the amount that suits them; at 0, Off.
pub(super) fn sharpness_hint(value: i64, upscaler: i64) -> Option<J> {
    if upscaler == UP_DLSS || upscaler == UP_DLAA {
        return Some(text_json("DLSS and DLAA look softer than the game's own upscaler: around 80% suits them."));
    }
    (value == 0).then(|| text_json("Off: the picture as it is."))
}

/// Frame generation multiplier's line: how many frames are made between each two of the game's (2x to 8x); at 2x
/// with AMD FSR 3.1 making them (`fsr3`), that it does.
pub(super) fn multiplier_hint(value: i64, fsr3: bool) -> J {
    if value == 2 && fsr3 {
        return text_json(
            "One made frame between each two of the game's, by AMD FSR 3.1 from the scene's depth and motion.",
        );
    }
    const MADE: [&str; 7] = [
        "One made frame",
        "Two made frames",
        "Three made frames",
        "Four made frames",
        "Five made frames",
        "Six made frames",
        "Seven made frames",
    ];
    let i = usize::try_from(value.clamp(2, 8) - 2).unwrap_or(0);
    with("%s between each two of the game's.", vec![text_json(MADE[i])])
}

/// The Render resolution row's choices' percentages, by index (`Auto (dynamic)` 0).
const RESOLUTION_PERCENT: [i64; 10] = [0, 100, 75, 67, 50, 58, 33, 42, 83, 92];

/// The Render resolution's line: the value chosen (`value` its index) for the Upscaler (`upscaler` its index).
pub(super) fn resolution_hint(value: i64, upscaler: i64) -> Option<J> {
    let p = usize::try_from(value).ok().and_then(|i| RESOLUTION_PERCENT.get(i).copied())?;
    let line = match upscaler {
        UP_DLAA => "DLAA: the 3D at the picture's full size, anti-aliased by DLSS. The sharpest, and the heaviest.",
        UP_FSR4_AA => "FSR 4's native AA: the 3D at the picture's full size. The sharpest, and the heaviest.",
        UP_XESS_AA => "XeSS's Native AA: the 3D at the picture's full size. The sharpest, and the heaviest.",
        UP_DLSS => match p {
            0 => "The game lowers it when the GPU is busy, and DLSS follows. Set Sharpness to around 80%.",
            92 | 83 | 75 => "Between Native and Quality: sharper than Quality, a little slower.",
            67 => "DLSS's Quality mode: its sharpest from a smaller 3D. Set Sharpness to around 80%.",
            58 => "Between Quality and Performance. Set Sharpness to around 80%.",
            50 => "Faster, and softer. Set Sharpness to around 80%.",
            42 => "Between Performance and Ultra Performance.",
            33 => "DLSS's fastest mode, and its softest. Set Sharpness to around 80%.",
            _ => return None,
        },
        UP_FSR3 | UP_FSR4 => match p {
            0 => "The game lowers it when the GPU is busy, and FSR follows.",
            100 => {
                "FSR 3.1's native AA: the 3D at the picture's full size, anti-aliased by FSR. The sharpest, and the \
                 heaviest."
            }
            92 | 83 | 75 => "Between native AA and Quality: sharper than Quality, a little slower.",
            67 => "FSR's Quality mode, 1.5x: the sharpest of AMD's upscaling modes.",
            58 => "FSR's Balanced mode, 1.7x.",
            50 => "FSR's Performance mode, 2x: faster, and softer.",
            33 => "FSR's Ultra Performance mode, 3x: its fastest, and its softest.",
            _ => return None,
        },
        UP_XESS => match p {
            0 => "The game lowers it when the GPU is busy, and XeSS follows.",
            92 | 83 => "XeSS's Ultra Quality Plus mode, 1.3x: sharper than Ultra Quality, a little slower.",
            75 => "Between Ultra Quality Plus and Ultra Quality, under XeSS's Ultra Quality mode.",
            67 => "XeSS's Ultra Quality mode, 1.5x.",
            58 => "Between XeSS's Quality and Balanced, under its Balanced mode.",
            50 => "XeSS's Balanced mode, 2x: faster, and softer.",
            33 => "XeSS's Ultra Performance mode, 3x: its fastest, and its softest.",
            _ => return None,
        },
        UP_OFF => match p {
            0 => "The game lowers it when the GPU is busy; the 3D is stretched from whatever size it draws.",
            100 => "The 3D at the output's full size, not stretched: the sharpest, but its edges stay jagged.",
            _ => "A steady size, stretched to the output: lower is faster, and blurrier.",
        },
        _ => match p {
            0 => "The game lowers it when the GPU is busy.",
            100 => "The 3D at the output's full size: the sharpest, and the slowest.",
            _ => "A steady size: lower is faster, and softer.",
        },
    };
    Some(text_json(line))
}

/// Output device's line, the same for every choice.
pub(super) const OUTPUT_DEVICE_LINE: &str =
    "Where the game plays sound. A change briefly restarts only the audio stream.";
/// A microphone of the list's line (the Microphone row past Off and Default).
pub(super) const MICROPHONE_LINE: &str = "This microphone, by its name. A change applies at once.";

/// The Aspect ratio's line for a shape of the list (`"21:9"`, `own` the monitor's): the monitor's own fills it,
/// wider or narrower than 16:9 says so, 16:9 itself is the game's.
pub(super) fn aspect_hint(shape: &str, own: bool) -> Option<J> {
    if own {
        return Some(text_json(
            "Your monitor's own shape: the picture fills it. The HUD keeps its 16:9 shape in the middle.",
        ));
    }
    let (w, h) = shape.split_once(':')?;
    let r = w.trim().parse::<f64>().ok()? / h.trim().parse::<f64>().ok().filter(|h| *h > 0.0)?;
    let game = 16.0 / 9.0;
    Some(text_json(if r > game * 1.01 {
        "Wider than 16:9: the camera sees more at the sides. The HUD and menus keep the middle 16:9."
    } else if r < game * 0.99 {
        "Narrower than 16:9: the picture keeps its height, and the HUD fills its width."
    } else {
        "The game's own shape."
    }))
}

/// The Output resolution's line for a size of the list, against the screen's own (`native`: the list's native
/// size, none when it is not known): its own, larger or smaller.
pub(super) fn output_size_hint(
    z: &host_sys::settings_link::LsSize,
    native: Option<&host_sys::settings_link::LsSize>,
) -> Option<J> {
    if z.custom != 0 {
        return Some(text_json("Your own size, from Custom output size below."));
    }
    if z.native != 0 {
        return Some(text_json(
            "Your screen's own size: the HUD and text pixel for pixel, nothing to scale to the window.",
        ));
    }
    if z.reduced != 0 {
        return Some(text_json("The game's own reduced size, 80% of its 2560x1440: lighter on the GPU."));
    }
    let n = native?;
    let (pw, ph) = if z.picture_w != 0 { (z.picture_w, z.picture_h) } else { (z.w, z.h) };
    Some(text_json(if u32::from(pw) * u32::from(ph) > u32::from(n.w) * u32::from(n.h) {
        "Larger than your screen: drawn bigger, then scaled down to the window. Sharper, and slower. The game's render \
         targets get a bigger GPU pool, so a full-size 3D fits."
    } else {
        "Smaller than your screen: faster, and scaled up to the window."
    }))
}

/// Test microphone's text: what a press does now (`microphone` the Microphone row's value, 0 Off; `testing` the
/// test runs).
pub(super) fn mic_test_text(microphone: i64, testing: bool) -> J {
    text_json(if microphone == 0 {
        "Microphone Off"
    } else if testing {
        "Stop test"
    } else {
        "Start test"
    })
}

/// Motion controls' text: the choice, and whether a connected controller has a gyroscope (`gyro`: 2 one does, 1 the
/// pad has none, 0 no controller); `None` while it is not known (the choice's own text).
pub(super) fn gyro_text(on: bool, gyro: i32) -> Option<J> {
    Some(text_json(match (gyro, on) {
        (2, true) => "On (gyro found)",
        (2, false) => "Off (gyro found)",
        (1, true) => "On (no gyro on this pad)",
        (1, false) => "Off (no gyro on this pad)",
        (0, true) => "On (no controller)",
        (0, false) => "Off (no controller)",
        _ => return None,
    }))
}

/// A chosen device that is not connected, as its row's last entry: its saved name (else `fallback`, "Selected
/// output"), then " (not connected)".
pub(super) fn not_connected(name: &str, fallback: Option<&str>) -> J {
    let name = match (name.is_empty(), fallback) {
        (true, Some(f)) => text_json(f),
        _ => json!({ "key": "%s", "vars": [name] }),
    };
    with("%s%s", vec![name, text_json(" (not connected)")])
}

/// The Microphone row's line while the chosen one is not connected.
pub(super) const MIC_MISSING_LINE: &str = "Not plugged in: Default stands in until it is back.";

/// The DLSS model's text while `RX_VK_DLSS_PRESET` chooses (`preset`: `'0'` NVIDIA's default, else its letter), or
/// at K on a card under 7 GB (`small`: it draws as CNN (E)); `None` otherwise (the choice's own).
pub(super) fn dlss_model_text(value: i64, preset: u8, small: bool) -> Option<J> {
    match preset {
        0 => (value == 0 && small).then(|| text_json("CNN (E)")),
        b'0' => Some(text_json("NVIDIA default (RX_VK_DLSS_PRESET)")),
        p => Some(with("Preset %c (RX_VK_DLSS_PRESET)", vec![json!(char::from(p).to_string())])),
    }
}

/// The DLSS model's line at K on a card under 7 GB.
pub(super) const DLSS_CNN_LINE: &str = "NVIDIA's CNN model, chosen for graphics cards with less than 7 GB of memory: less \
                                        video memory and GPU time than the transformer.";

/// Controller sync's text by its value: which one waits, and how long.
pub(super) fn sync_text(ms: i64) -> J {
    match ms {
        ..0 => with("TV waits %d ms", vec![json!(-ms)]),
        0 => with("%d ms", vec![json!(0)]),
        _ => with("Controller waits %d ms", vec![json!(ms)]),
    }
}

/// DLSS 5's Skin structure's value (`dlss5_skin`): Follows local structure below 0, else hundredths of 0 to 2 (`"0.74"`), as
/// main's row showed it.
pub(super) fn dlss5_skin_text(v: i64) -> J {
    if v < 0 { text_json("Follows local structure") } else { with("%d.%02d", vec![json!(v / 100), json!(v % 100)]) }
}

/// The Upscaler values DLSS 5 runs behind (`gpu/vk/upscaler_rows.h` `supports_nr`): DLSS, DLAA, FSR 3.1, FSR 4 and its
/// native AA. XeSS is left out until its inputs are checked.
pub(super) fn dlss5_upscaler(upscaler: i64) -> bool {
    matches!(upscaler, 1..=5)
}

/// A GPU of the list by its index and name (`"0: NVIDIA GeForce RTX 3090"`), `Device N` when it has none.
pub(super) fn gpu_choice(i: usize, name: &str) -> J {
    if name.is_empty() {
        with("%d: Device %d", vec![json!(i), json!(i)])
    } else {
        with("%d: %s", vec![json!(i), json!(name)])
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn status() -> LsRendererStatus {
        LsRendererStatus::default()
    }
    fn key(j: &J) -> &str {
        j["key"].as_str().expect("a key")
    }

    #[test]
    fn streamline_names_dlss_fg_and_says_its_restarts_and_its_pacing() {
        let mut s = status();
        assert_eq!(framegen_by_text(0, &s), None, "no Streamline: the choice's own name");
        s.fg_bits = FG_STREAMLINE;
        assert_eq!(framegen_by_text(0, &s), Some(text_json("DLSS FG (Streamline)")));
        assert_eq!(framegen_by_text(1, &s), None, "Built-in FG");
        s.fg_unavailable = FG_SKIP_DEVICE;
        assert_eq!(framegen_by_text(0, &s), None, "DLSS FG not offered");
        s.fg_unavailable = 0;
        // (the restart's line before any other: starting it, stopping it)
        s.fg_bits = FG_STREAMLINE_RESTART;
        assert_eq!(framegen_by_hint(1, 2, &s), Some(text_json(SL_STARTS)));
        s.fg_bits = FG_STREAMLINE | FG_STREAMLINE_RESTART;
        assert_eq!(framegen_by_hint(0, 0, &s), Some(text_json(SL_STOPS)));
        // (DLSS FG making the frames: through Streamline, or NGX's where the Upscaler keeps Streamline out)
        s.fg_maker = FG_DLSS;
        s.fg_bits = FG_STREAMLINE;
        assert_eq!(framegen_by_hint(0, 2, &s), Some(text_json(SL_MAKES)));
        s.fg_bits = FG_UPSCALER_KEEPS_OUT;
        assert_eq!(framegen_by_hint(0, 2, &s), Some(text_json(SL_UPSCALER)));
        s.fg_bits = 0;
        assert_eq!(framegen_by_hint(0, 2, &s), None, "NGX's DLSS FG: the choice's own line");
    }

    #[test]
    fn a_change_that_waits_for_a_restart_reads_as_what_runs() {
        let mut s = status();
        s.fg_maker = FG_BUILT_IN;
        s.fg_bits = FG_WAITS_RESTART;
        s.fg_running = 2;
        // (Auto chosen, 2x still running until the restart: no Auto maker's name, and the fixed multiplier's reason)
        assert_eq!(framegen_text(1, &s), None);
        s.fg_skip = FG_SKIP_INPUTS;
        let now = framegen_by_hint(0, 1, &s).expect("not DLSS FG now");
        assert_eq!(key(&now), "Not DLSS FG now: %s");
        assert_eq!(key(&now["vars"][0]), skip_text(FG_SKIP_INPUTS, 0).map(|j| key(&j).to_owned()).unwrap());
        // (Off chosen, nothing running yet: no maker)
        s.fg_running = 0;
        assert_eq!(framegen_by_hint(0, 2, &s), None);
        s.fg_bits = 0;
        assert_eq!(framegen_text(1, &s), Some(text_json("Auto (Built-in FG)")), "no restart waiting: the row's value");
    }

    #[test]
    fn the_renderer_says_the_frame_generation_rows_restarts() {
        assert_eq!(renderer_restarts(0).count(), 0);
        assert_eq!(renderer_restarts(FG_WAITS_RESTART).collect::<Vec<_>>(), ["frame_generation"]);
        assert_eq!(
            renderer_restarts(FG_WAITS_RESTART | FG_STREAMLINE_RESTART | FG_STREAMLINE).collect::<Vec<_>>(),
            ["frame_generation", "frame_generation_by"]
        );
    }

    #[test]
    fn reflex_under_streamline_says_it_is_kept_on_and_its_limit_while_frames_are_made() {
        let mut s = status();
        assert_eq!(reflex_hint(0, &s), None, "no Streamline: the choice's own");
        s.fg_bits = FG_STREAMLINE;
        assert_eq!(reflex_hint(0, &s), Some(text_json("NVIDIA Streamline keeps Reflex on: Off is On here.")));
        s.fg_maker = FG_DLSS;
        let boost = reflex_hint(2, &s).expect("On + Boost");
        assert!(key(&boost).starts_with("Through NVIDIA Streamline, the GPU's clocks kept up."), "{boost}");
        assert!(key(&boost).contains("116 FPS at 120 Hz"), "the limit while DLSS-G makes frames");
    }

    #[test]
    fn hdr_says_why_the_picture_stays_sdr() {
        let mut s = status();
        assert_eq!(hdr_hint(1, &s), None, "HDR runs");
        s.hdr_sdr_why = 2;
        assert_eq!(hdr_hint(0, &s), None, "HDR is off");
        assert_eq!(
            hdr_hint(1, &s),
            Some(text_json("The picture stays SDR: HDR is off for this display in Windows' display settings."))
        );
        s.hdr_sdr_why = 9;
        assert!(key(&hdr_hint(2, &s).expect("a line")).starts_with("The picture stays SDR: the display offers"));
    }

    #[test]
    fn framegen_auto_names_its_maker() {
        let mut s = status();
        s.fg_maker = FG_FSR3;
        assert_eq!(framegen_text(1, &s), Some(text_json("Auto (FSR 3.1 FG)")));
        assert_eq!(framegen_text(2, &s), None, "Fixed");
        s.fg_maker = FG_BUILT_IN;
        assert_eq!(framegen_text(1, &s), Some(text_json("Auto (Built-in FG)")));
        s.fg_maker = 2;
        assert_eq!(framegen_text(1, &s), None, "DLSS FG: Auto alone");
    }

    #[test]
    fn framegen_by_says_why_dlss_fg_cannot_run_or_is_paused() {
        let mut s = status();
        assert_eq!(framegen_by_hint(0, 2, &s), None, "DLSS FG makes them");
        s.fg_maker = FG_DLSS_PAUSED;
        assert_eq!(framegen_by_hint(0, 2, &s), Some(text_json(PAUSED)));
        s.fg_maker = FG_FSR3;
        s.fg_skip = FG_SKIP_TOO_MANY;
        s.fg_most = 3;
        let now = framegen_by_hint(0, 2, &s).expect("not now");
        assert_eq!(key(&now), "Not DLSS FG now: %s");
        assert_eq!(now["vars"][0]["vars"][0], json!(3));
        let auto = framegen_by_hint(0, 1, &s).expect("auto");
        assert_eq!(
            auto["vars"][0],
            text_json("DLSS Frame Generation makes a fixed 2x and up, not Frame generation's Auto.")
        );
        s.fg_unavailable = FG_SKIP_DEVICE;
        s.dlss_why = 3;
        let off = framegen_by_hint(0, 2, &s).expect("cannot");
        assert_eq!(key(&off), "DLSS FG cannot run: %s");
        assert_eq!(off["vars"][0], text_json("DLSS and DLAA: need an NVIDIA RTX GPU."));
        assert_eq!(framegen_by_hint(1, 2, &s), None, "Built-in FG chosen");
        s.fg_unavailable = FG_SKIP_OFF;
        assert_eq!(
            framegen_by_hint(2, 2, &s).expect("off")["vars"][0],
            text_json("DLSS Frame Generation is turned off for this run (RX_VK_DLSS_FG=0).")
        );
        s.fg_unavailable = FG_FORCED;
        assert_eq!(key(&framegen_by_hint(1, 2, &s).expect("forced")), "%s is set: it chooses for this run.");
    }

    #[test]
    fn the_nfc_scan_says_what_it_did() {
        let mut s = status();
        assert_eq!(nfc_scan_hint(&s), None);
        s.nfc_scan = 3;
        assert_eq!(
            nfc_scan_hint(&s),
            Some(text_json("No tag was found in ten seconds. Hold it flat on the controller's logo and scan again."))
        );
        s.nfc_scan = 2;
        s.nfc_scan_name[..5].copy_from_slice(b"Epona");
        let saved = nfc_scan_hint(&s).expect("saved");
        assert!(key(&saved).starts_with("Saved as \"%s\""));
        assert_eq!(saved["vars"][0], json!("Epona"));
    }

    #[test]
    fn the_weak_laptop_says_applied() {
        let mut s = status();
        assert_eq!(laptop_text(&s), None);
        s.laptop_applied = 1;
        assert_eq!(laptop_text(&s), Some(text_json("Applied")));
    }

    #[test]
    fn the_games_upscaler_says_why_xess_is_not_offered() {
        let mut caps = LsCapabilities::default();
        let own = text_json("The game's own network.");
        assert_eq!(game_upscaler_hint(own.clone(), &caps), own, "every one offered");
        let xess = b"Intel XeSS: off for this run (RX_VK_XESS=0).";
        caps.upscaler_why[2][..xess.len()].copy_from_slice(xess);
        let line = game_upscaler_hint(own.clone(), &caps);
        assert_eq!(line, with("%s %s", vec![own, text_json("Intel XeSS: off for this run (RX_VK_XESS=0).")]));
    }

    #[test]
    fn threaded_rendering_says_the_environment_chooses() {
        assert_eq!(threaded_env_hint(|_| false), None);
        let line = threaded_env_hint(|k| k == "RX_VK_RECORDER").expect("set");
        assert_eq!(line, with("%s is set: it chooses for this run.", vec![json!("RX_VK_RECORDER")]));
        assert_eq!(threaded_env_hint(|_| true).expect("both")["vars"][0], json!("RX_VK_ASYNC"), "the first named");
    }

    #[test]
    fn the_rows_lines_by_value_are_the_old_renderers() {
        assert_eq!(
            toggle_hint("frame_pacing", false),
            Some(text_json(
                "As soon as it is ready. Frame generation's fixed multipliers show each frame at its own time."
            ))
        );
        assert_eq!(toggle_hint("invert_mouse_vertical", false), None, "no line Off");
        assert_eq!(toggle_hint("vsync", true), None, "a choice's are its declaration's");
        assert_eq!(
            sharpness_hint(40, UP_DLAA).map(|j| key(&j).to_owned()).as_deref(),
            Some("DLSS and DLAA look softer than the game's own upscaler: around 80% suits them.")
        );
        assert_eq!(sharpness_hint(0, 0), Some(text_json("Off: the picture as it is.")));
        assert_eq!(sharpness_hint(30, 0), None);
        assert_eq!(multiplier_hint(4, false)["vars"][0], text_json("Three made frames"));
        assert!(key(&multiplier_hint(2, true)).ends_with("by AMD FSR 3.1 from the scene's depth and motion."));
        assert_eq!(
            resolution_hint(3, UP_FSR3),
            Some(text_json("FSR's Quality mode, 1.5x: the sharpest of AMD's upscaling modes."))
        );
        assert_eq!(resolution_hint(7, UP_FSR3), None, "42% is no FSR step");
        assert_eq!(
            resolution_hint(2, UP_OFF),
            Some(text_json("A steady size, stretched to the output: lower is faster, and blurrier."))
        );
        assert_eq!(mic_test_text(1, true), text_json("Stop test"));
        assert_eq!(mic_test_text(0, true), text_json("Microphone Off"));
    }

    #[test]
    fn a_list_choices_line_compares_it() {
        assert_eq!(
            key(&aspect_hint("21:9", false).expect("wider")),
            "Wider than 16:9: the camera sees more at the sides. The HUD and menus keep the middle 16:9."
        );
        assert!(key(&aspect_hint("4:3", false).expect("narrower")).starts_with("Narrower than 16:9"));
        assert!(key(&aspect_hint("32:9", true).expect("own")).starts_with("Your monitor's own shape"));
        assert_eq!(aspect_hint("", false), None);
        use host_sys::settings_link::LsSize;
        let native = LsSize { w: 2560, h: 1440, native: 1, ..LsSize::default() };
        assert!(key(&output_size_hint(&native, Some(&native)).expect("own")).starts_with("Your screen's own size"));
        let big = LsSize { w: 3840, h: 2160, ..LsSize::default() };
        assert!(key(&output_size_hint(&big, Some(&native)).expect("larger")).starts_with("Larger than your screen"));
        let small = LsSize { w: 1280, h: 720, ..LsSize::default() };
        assert!(
            key(&output_size_hint(&small, Some(&native)).expect("smaller")).starts_with("Smaller than your screen")
        );
        assert_eq!(output_size_hint(&small, None), None);
    }

    #[test]
    fn motion_controls_say_whether_a_gyro_is_there() {
        assert_eq!(gyro_text(true, 2), Some(text_json("On (gyro found)")));
        assert_eq!(gyro_text(false, 1), Some(text_json("Off (no gyro on this pad)")));
        assert_eq!(gyro_text(true, -1), None, "not known: the choice's own");
    }

    #[test]
    fn the_rows_state_the_game_is_given_words_them() {
        let selected = not_connected("", Some("Selected output"));
        assert_eq!(selected, with("%s%s", vec![text_json("Selected output"), text_json(" (not connected)")]));
        assert_eq!(not_connected("USB mic", None)["vars"][0], json!({ "key": "%s", "vars": ["USB mic"] }));
        assert_eq!(dlss_model_text(0, 0, true), Some(text_json("CNN (E)")));
        assert_eq!(dlss_model_text(1, 0, true), None);
        assert_eq!(dlss_model_text(2, b'0', false), Some(text_json("NVIDIA default (RX_VK_DLSS_PRESET)")));
        assert_eq!(dlss_model_text(2, b'K', false).expect("K")["vars"][0], json!("K"));
        assert_eq!(sync_text(-30), with("TV waits %d ms", vec![json!(30)]));
        assert_eq!(sync_text(40), with("Controller waits %d ms", vec![json!(40)]));
        assert_eq!(gpu_choice(1, ""), with("%d: Device %d", vec![json!(1), json!(1)]));
        let custom = host_sys::settings_link::LsSize { w: 3000, h: 1500, custom: 1, ..Default::default() };
        assert_eq!(output_size_hint(&custom, None), Some(text_json("Your own size, from Custom output size below.")));
    }
}
