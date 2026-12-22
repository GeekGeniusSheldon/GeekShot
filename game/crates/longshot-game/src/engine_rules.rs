//! What the engine's settings do to each other, the game's alone: the Quality preset's tables, Auto (this PC) (its
//! choice at a start, its Render resolution for the upscaler that runs, its tuning in play), a
//! low-spec first start, and the Render resolution held to the Upscaler's stops. The renderer reports facts (this PC's
//! hardware, what it measured in play) and runs the values it is given; it makes none of these rules. The Render
//! resolution's steps are also the renderer's (`gpu/vk/upscaler_rows.h`, which it runs): a test holds the two together.
//!
//! Values here are the options file's (a choice's `first` plus its index), as [`crate::options_store`] reads them.

/// The Upscaler row's canonical dense values (`game/upscalers.toml` order): Game's own, DLSS, FSR 3.1, FSR 4,
/// XeSS, Snapdragon GSR 2, MAKO Scaler, Off. Native AA at 100% is `{engine, twelfth = 12}`.
pub mod up {
    use host_sys::upscaler_spec::{UPSCALER_COUNT, Upscaler};

    /// The game's own network.
    pub const GAME: i64 = Upscaler::Game as i64;
    /// NVIDIA DLSS.
    pub const DLSS: i64 = Upscaler::Dlss as i64;
    /// AMD FSR 3.1.
    pub const FSR3: i64 = Upscaler::Fsr3 as i64;
    /// AMD FSR 4.
    pub const FSR4: i64 = Upscaler::Fsr4 as i64;
    /// Intel XeSS.
    pub const XESS: i64 = Upscaler::Xess as i64;
    /// Snapdragon GSR 2.
    pub const SGSR2: i64 = Upscaler::Sgsr2 as i64;
    /// MAKO's spatial upscaler.
    pub const MAKO: i64 = Upscaler::Mako as i64;
    /// No upscaler.
    pub const OFF: i64 = Upscaler::Off as i64;
    /// How many.
    pub const COUNT: i64 = UPSCALER_COUNT as i64;
}

fn spec_for(u: i64) -> &'static host_sys::upscaler_spec::UpscalerSpec {
    usize::try_from(u)
        .ok()
        .and_then(|i| host_sys::upscaler_spec::UPSCALER_SPECS.get(i))
        .unwrap_or(&host_sys::upscaler_spec::UPSCALER_SPECS[0])
}

fn percent(twelfth: i64) -> i64 {
    host_sys::scale_twelfth::percent_of_twelfth(twelfth)
}

/// `snap_render`: the Render resolution `v` on the stops the upscaler `u` takes.
#[must_use]
pub fn snap_render(u: i64, v: i64) -> i64 {
    i64::from(host_sys::upscaler_spec::snap_twelfth(spec_for(u).manual_twelfths, v))
}

/// The Render resolution Dynamic resolution's Off falls back to with none remembered: 8/12 (67 %).
pub const DEFAULT_FIXED_TWELFTH: i64 = host_sys::scale_twelfth::DEFAULT_FIXED_TWELFTH as i64;

/// Whether a Render resolution value is a fixed stop (a percentage), not Auto.
#[must_use]
pub fn fixed_stop(v: i64) -> bool {
    percent(v) != 0
}

/// `dynamic_resolution_on`: Dynamic resolution as its row shows it: on while Render resolution is Auto (0).
#[must_use]
pub fn dynamic_resolution_on(res: i64) -> bool {
    percent(res) == 0
}

/// `toggle_dynamic_resolution`: Dynamic resolution turned on or off, returning the new canonical Render resolution
/// twelfth (`0` = Auto when enabled; last fixed stop snapped to `u`'s manual stops when disabled), keeping the last
/// fixed stop in `last_fixed` across toggles (Quality 67 % with none). Never mutates `dlss`.
#[must_use]
pub fn toggle_dynamic_resolution(u: i64, res: i64, enable: bool, last_fixed: &mut i64) -> i64 {
    if enable {
        if percent(res) != 0 {
            *last_fixed = res;
        }
        return 0;
    }
    let pick = if percent(*last_fixed) != 0 { *last_fixed } else { DEFAULT_FIXED_TWELFTH };
    let snapped = snap_render(u, pick);
    if percent(snapped) != 0 { snapped } else { DEFAULT_FIXED_TWELFTH }
}

/// The capability that lets an Upscaler value run (`LsCapabilities.has`), `None` for those that always run.
fn upscaler_cap(u: i64) -> Option<&'static str> {
    spec_for(u).cap
}

/// The upscaler that runs for the Upscaler row's `u` on this PC: `u` when it can run here (`has` the capability's), else
/// the game's own, as the renderer falls back.
#[must_use]
pub fn running_upscaler(u: i64, has: impl Fn(&str) -> bool) -> i64 {
    if !(0..up::COUNT).contains(&u) {
        return up::GAME;
    }
    match upscaler_cap(u) {
        Some(cap) if !has(cap) => up::GAME,
        _ => u,
    }
}

/// The Quality preset's tiers' rows, Minimum to Ultra: Render resolution, Window scaling
/// filter, Sharpness, Frame pacing, Game speed and Profile.
/// Balanced, High, and Ultra ask for `12` (100%): on engines where 100% is full-scale Native AA (DLSS, FSR 4, XeSS),
/// [`preset_resolution_for`] caps `12` to `11` (92%) to match `main` and avoid 8 GB VRAM exhaustion with DLAA;
/// `Auto (this PC)` overrides resolution with `auto.resolution` / `best_step` (67% on temporal engines).
pub const PRESETS: [[i64; 6]; 5] = [
    [6, 2, 30, 1, 1, 1],  // Minimum (4GB VRAM / iGPU: 50%)
    [9, 2, 30, 1, 1, 0],  // Low (6GB VRAM: 75%)
    [12, 1, 30, 1, 1, 0], // Balanced (8GB VRAM: 100%)
    [12, 2, 40, 1, 1, 0], // High (12GB VRAM: 100%)
    [12, 2, 50, 1, 1, 0], // Ultra (16GB+ VRAM: 100%)
];
/// The keys of [`PRESETS`]' columns.
pub const PRESET_KEYS: [&str; 6] =
    ["resolution", "upscaling", "sharpness", "frame_pacing", "game_speed", "handheld_profile"];
/// The Quality preset's Auto (this PC).
pub const AUTO_PRESET: i64 = 6;

/// What Auto (this PC) chose for this PC (the renderer's `auto_choice`, from `LsCapabilities`): its tier (0 none yet),
/// Upscaler and Render resolution (0 the tier's).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct AutoChoice {
    /// 1 Minimum to 5 Ultra, 0 not known.
    pub tier: i64,
    /// Its Upscaler row value.
    pub upscaler: i64,
    /// Its Render resolution row value, 0 the tier's.
    pub resolution: i64,
}

/// Render resolution a preset tier's target maps to on `running`: caps `12` (100%) to `11` (92%) on engines whose
/// `100%` stop is full-scale Native AA (DLSS, FSR 4, XeSS), preserving `main`'s 92% ceiling on Balanced/High/Ultra.
fn preset_resolution_for(running: i64, target: i64) -> i64 {
    let capped = if target == 12 && spec_for(running).native_aa_label.is_some() { 11 } else { target };
    snap_render(running, capped)
}

/// The lines a Quality preset `p` sets, given the Upscaler row's value now and whether
/// an upscaler runs here. Custom (0) sets `memory_budget` alone; Auto (6) with no choice yet sets nothing. The preset
/// itself is not among them (the caller set it); the Shadow resolution's Auto is [`SHADOW_RESOLUTION`]'s.
#[must_use]
pub fn preset_lines(p: i64, dlss: i64, has: impl Fn(&str) -> bool, auto: AutoChoice) -> Vec<(&'static str, i64)> {
    if p == AUTO_PRESET {
        if auto.tier < 1 || auto.tier > 5 {
            return Vec::new();
        }
        // (the Upscaler first: the tier's Render resolution is snapped to it)
        let mut out = vec![("dlss", auto.upscaler)];
        out.extend(preset_lines(auto.tier, auto.upscaler, &has as &dyn Fn(&str) -> bool, AutoChoice::default()));
        let set = |out: &mut Vec<(&'static str, i64)>, k: &'static str, v: i64| {
            if let Some(l) = out.iter_mut().find(|l| l.0 == k) {
                l.1 = v;
            } else {
                out.push((k, v));
            }
        };
        if auto.tier == 1 {
            set(&mut out, "upscaling", 0);
            set(&mut out, "sharpness", 0);
        }
        set(&mut out, "handheld_profile", 0);
        if auto.resolution != 0 {
            set(&mut out, "resolution", snap_render(running_upscaler(auto.upscaler, &has), auto.resolution));
        }
        return out;
    }
    let mut out = Vec::new();
    if let Some(row) = usize::try_from(p - 1).ok().and_then(|i| PRESETS.get(i)) {
        out.extend(PRESET_KEYS.iter().zip(row).map(|(k, v)| (*k, *v)));
        let res = preset_resolution_for(running_upscaler(dlss, &has), row[0]);
        out[0].1 = res;
    }
    out.push(("memory_budget", p.clamp(0, 5)));
    out
}

/// The shadows system mod's setting a tier sets to its Auto (0): `(mod's key, value)`.
pub const SHADOW_RESOLUTION: (&str, i32) = ("shadow_resolution", 0);

/// A first start on a PC the renderer runs as low spec (`RX_VK_LOW_SPEC`, its capabilities' `low_spec`): Minimum's
/// rows, then the plain window scale, Minimum's mip trimming; the preset left as it is. `dlss`: the Upscaler row's value,
/// `has`: what runs here. With the Shadow resolution's Auto ([`SHADOW_RESOLUTION`]).
#[must_use]
pub fn low_spec_lines(dlss: i64, has: impl Fn(&str) -> bool) -> Vec<(&'static str, i64)> {
    vec![
        ("resolution", snap_render(running_upscaler(dlss, has), 6)),
        ("frame_pacing", 1),
        ("game_speed", 1),
        ("handheld_profile", 1),
        ("upscaling", 0),
        ("sharpness", 0),
        ("memory_budget", 1),
    ]
}

/// Whether Auto (this PC) sets its rows once the renderer knows the card: on a first start (no settings file) unless
/// `auto_off` (`RX_VK_AUTO_PRESET=0`, or a low-spec start); else on Auto when the hardware's `fingerprint` is not the
/// one it chose for before (`auto_for`, 0 none). A fingerprint of 0 (not known) sets nothing.
#[must_use]
pub fn auto_chooses(first: bool, preset: i64, fingerprint: u64, auto_for: u64, auto_off: bool) -> bool {
    if fingerprint == 0 || (first && auto_off) {
        return false;
    }
    first || (preset == AUTO_PRESET && fingerprint != auto_for)
}

/// The Render resolution Auto (this PC) moves to when the upscaler that runs is not the one it chose
/// (`resolution_for`): the tier's own while another runs and the resolution is still the choice's; the choice's again
/// once its upscaler runs and the resolution is the tier's own. `running`: the upscaler that runs for the Upscaler row,
/// `res` the Render resolution now; `None`: nothing to move.
#[must_use]
pub fn auto_resolution_for(auto: AutoChoice, running: i64, res: i64) -> Option<i64> {
    // (Off and the game's own never fall back: nothing is missing, so a step the tuning made to the tier's own share stays)
    if !(1..=5).contains(&auto.tier) || auto.upscaler == up::GAME || auto.upscaler == up::OFF || auto.resolution == 0 {
        return None;
    }
    let own = usize::try_from(auto.tier - 1).ok().and_then(|i| PRESETS.get(i)).map_or(0, |r| r[0]);
    let chosen = snap_render(auto.upscaler, auto.resolution);
    let to = if running != auto.upscaler && res == chosen && own != chosen {
        own
    } else if running == auto.upscaler && res == own && own != chosen {
        auto.resolution
    } else {
        return None;
    };
    let to = preset_resolution_for(running, to);
    (to != res).then_some(to)
}

/// What the renderer measured in play over its last windows (`LsRendererStatus.auto_load`, `gpu/vk/auto_settings.h`
/// `measure`): a fact, whatever the settings say; what to do with it is [`auto_tune`]'s.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Load {
    /// Frames missed (under 95 % of the cap) with the GPU over 90 % of the cap's frame time, where a smaller picture (two
    /// steps down) would reach the cap.
    Over,
    /// Else frames missed, the GPU idle a quarter of the frame shown or more: the CPU holds it.
    CpuBound,
    /// The cap held, the GPU under 50 % of its frame time.
    Room,
    /// None of them (the GPU the limit where no smaller picture reaches the cap among them).
    Held,
}

impl Load {
    /// The status's number (`LS_LOAD_*`); `None` for 0, nothing measured yet.
    #[must_use]
    pub fn of(n: u8) -> Option<Self> {
        Some(match n {
            1 => Self::Over,
            2 => Self::CpuBound,
            3 => Self::Room,
            4 => Self::Held,
            _ => return None,
        })
    }
}

/// The most steps Auto (this PC)'s tuning makes on one PC.
pub const AUTO_MAX_STEPS: i64 = 2;

/// Auto (this PC)'s tuning so far, kept in the `auto_steps` setting (`<steps>,<went_down>`) so a restart keeps the
/// no-seesaw rule: at most [`AUTO_MAX_STEPS`] steps, never one up after one down.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Tuning {
    /// The steps made.
    pub steps: i64,
    /// One of them was down.
    pub went_down: bool,
}

impl Tuning {
    /// `auto_steps`'s text read (`"2,1"`); none for anything else.
    #[must_use]
    pub fn parse(text: &str) -> Self {
        let mut it = text.trim().split(',').map(|p| p.trim().parse::<i64>().ok());
        match (it.next().flatten(), it.next().flatten()) {
            (Some(s), Some(d)) => Self { steps: s.max(0), went_down: d != 0 },
            _ => Self::default(),
        }
    }

    /// As `auto_steps` keeps it.
    #[must_use]
    pub fn text(self) -> String {
        format!("{},{}", self.steps, u8::from(self.went_down))
    }
}

/// What the tuning does with a measurement.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Tuned {
    /// The Render resolution to this: one step lighter or heavier.
    Step(i64),
    /// The CPU holds the frame rate: nothing changed, done for this run (not for good: early in play pipelines may
    /// still compile and textures stream in).
    CpuBound,
    /// Done on this PC (`auto_tuned` set to `auto_for`), the resolution kept.
    Settled,
}

/// The largest Render resolution the tuning raises to (`best_step`): Quality (67 %) for temporal engines, 100 %
/// for spatial engines; never a full-scale Native, whose larger images 8 GB cards ran out of memory with.
#[must_use]
pub fn best_step(u: i64) -> i64 {
    i64::from(spec_for(u).auto_tune_max_twelfth)
}

/// `step`: the upscaler `u`'s Render resolution step after `v` (`dir` > 0: the next, smaller one) or before it.
#[must_use]
pub fn step(u: i64, v: i64, dir: i64) -> i64 {
    i64::from(host_sys::upscaler_spec::step_twelfth(spec_for(u).manual_twelfths, v, dir))
}

/// `tune_step`: Auto (this PC)'s in-play tuning step after `v` (`dir` > 0: lighter, `dir` < 0: heavier).
/// Walks `auto_tune_twelfths` rather than the manual slider so Game's own still reaches 67% in two steps from 100%
/// (skipping manual 83%) and DLSS / FSR 4 / XeSS still step straight into their named modes
/// (Quality 67% -> Balanced 58% -> Performance 50% -> Ultra Performance 33%).
#[must_use]
pub fn tune_step(u: i64, v: i64, dir: i64) -> i64 {
    i64::from(host_sys::upscaler_spec::step_twelfth(spec_for(u).auto_tune_twelfths, v, dir))
}

/// Auto (this PC)'s tuning in play (the renderer's `auto_settings.h` rules, the game's now): `u` the upscaler that runs,
/// `res` the Render resolution. One step smaller where frames are missed and the GPU is why; one larger, up to
/// [`best_step`], with room to spare and no step down before; at most [`AUTO_MAX_STEPS`]; else settled. `None`: no steps
/// to move along (Auto's dynamic share): nothing done.
#[must_use]
pub fn auto_tune(load: Load, u: i64, res: i64, t: &mut Tuning) -> Option<Tuned> {
    if percent(res) == 0 {
        return None;
    }
    let (lighter, heavier) = (tune_step(u, res, 1), tune_step(u, res, -1));
    let can_lighter = lighter != 0 && percent(lighter) < percent(res);
    let can_heavier = heavier != 0 && percent(heavier) > percent(res) && percent(heavier) <= percent(best_step(u));
    Some(match load {
        Load::Over if can_lighter && t.steps < AUTO_MAX_STEPS => {
            t.steps += 1;
            t.went_down = true;
            Tuned::Step(lighter)
        }
        Load::CpuBound => Tuned::CpuBound,
        Load::Room if can_heavier && !t.went_down && t.steps < AUTO_MAX_STEPS => {
            t.steps += 1;
            Tuned::Step(heavier)
        }
        _ => Tuned::Settled,
    })
}

#[cfg(test)]
mod tests {
    #[test]
    fn dynamic_resolution_toggles_as_the_renderers_row_did() {
        let mut last = DEFAULT_FIXED_TWELFTH;
        // (on from a fixed stop: Auto, the stop kept; off again: the stop back)
        assert_eq!(toggle_dynamic_resolution(up::DLSS, 7, true, &mut last), 0);
        assert_eq!(last, 7);
        assert!(dynamic_resolution_on(0) && !dynamic_resolution_on(7));
        assert_eq!(toggle_dynamic_resolution(up::DLSS, 0, false, &mut last), 7);
        // (on from fixed 100% Native AA: Auto, 12 kept; off: 12 again without touching dlss)
        assert_eq!(toggle_dynamic_resolution(up::DLSS, 12, true, &mut last), 0);
        assert_eq!(last, 12);
        assert_eq!(toggle_dynamic_resolution(up::DLSS, 0, false, &mut last), 12);
        assert!(!dynamic_resolution_on(12));
        // (none remembered: 8/12 = 67%)
        let mut none = 0;
        assert_eq!(toggle_dynamic_resolution(up::DLSS, 0, false, &mut none), DEFAULT_FIXED_TWELFTH);
    }

    use super::*;

    fn repo_file(rel: &str) -> String {
        let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../..").join(rel);
        std::fs::read_to_string(&path).unwrap_or_else(|e| panic!("{}: {e}", path.display()))
    }

    /// The numbers of `constexpr int <name>[] = {...};` in a C++ file.
    fn c_array(src: &str, name: &str) -> Vec<i64> {
        let at = src.find(&format!("constexpr int {name}[] = {{")).unwrap_or_else(|| panic!("{name} not found"));
        let body = &src[at..];
        let open = body.find('{').unwrap_or(0) + 1;
        let close = body.find('}').unwrap_or(0);
        body[open..close].split(',').map(|n| n.trim().parse().unwrap_or_else(|_| panic!("{name}: {n}"))).collect()
    }

    #[test]
    fn upscaler_spec_drives_render_resolution_stops() {
        use host_sys::upscaler_spec::{UPSCALER_SPECS, Upscaler, has_twelfth, spec_of};
        assert_eq!(spec_of(Upscaler::Game).manual_twelfths, UPSCALER_SPECS[up::GAME as usize].manual_twelfths);
        assert!(
            has_twelfth(spec_of(Upscaler::Game).manual_twelfths, 10),
            "Game's own manual stops include 83% (10/12)"
        );
        assert!(
            !has_twelfth(spec_of(Upscaler::Game).auto_tune_twelfths, 10),
            "Game's own Auto tuning omits 83% so two steps from 100% reach 67%"
        );
        assert_eq!(spec_of(Upscaler::Dlss).manual_twelfths, UPSCALER_SPECS[up::DLSS as usize].manual_twelfths);
        assert_eq!(spec_of(Upscaler::Fsr3).manual_twelfths, UPSCALER_SPECS[up::FSR3 as usize].manual_twelfths);
        assert_eq!(spec_of(Upscaler::Off).manual_twelfths, spec_of(Upscaler::Fsr3).manual_twelfths);
        assert_eq!(best_step(up::DLSS), 8);
        assert_eq!(best_step(up::XESS), 8);
        assert_eq!(best_step(up::GAME), 12);
    }

    #[test]
    fn off_uses_fsr3_steps() {
        use host_sys::upscaler_spec::{Upscaler, spec_of};
        assert_eq!(spec_of(Upscaler::Off).manual_twelfths, spec_of(Upscaler::Fsr3).manual_twelfths);
        assert_eq!(snap_render(up::OFF, 11), 11);
        assert_eq!(snap_render(up::OFF, 10), 10);
        assert_eq!(snap_render(up::OFF, 7), 7);
        assert_eq!(step(up::OFF, 12, 1), 11);
    }

    #[test]
    fn the_tiers_render_resolution_is_auto_settings() {
        // (Auto (this PC)'s tuning starts from its tier's Render resolution, gpu/vk/auto_settings.h kTierResolution,
        // index 0 none; the presets' column is the same)
        let tiers = c_array(&repo_file("gpu/vk/auto_settings.h"), "kTierResolution");
        assert_eq!(tiers[0], 0);
        assert_eq!(tiers[1..], PRESETS.map(|r| r[0]));
    }

    #[test]
    fn auto_chooses_on_a_first_start_and_when_the_hardware_changes() {
        assert!(auto_chooses(true, 0, 7, 0, false), "a first start");
        assert!(!auto_chooses(true, 0, 7, 0, true), "RX_VK_AUTO_PRESET=0 or a low-spec first start: the defaults kept");
        assert!(!auto_chooses(true, 0, 0, 0, false), "no fingerprint yet: nothing");
        assert!(auto_chooses(false, AUTO_PRESET, 7, 6, false), "on Auto, another PC");
        assert!(!auto_chooses(false, AUTO_PRESET, 7, 7, false), "on Auto, the same PC");
        assert!(!auto_chooses(false, 3, 7, 6, false), "another preset: Auto never comes back by itself");
    }

    #[test]
    fn autos_render_resolution_follows_the_upscaler_that_runs() {
        // (High with DLSS Quality 67 % (8/12) chosen: the game's own runs instead (an old driver), back to the tier's own 100 % (12/12);
        // DLSS again, back to the choice; a step the tuning made is left alone)
        let high = AutoChoice { tier: 4, upscaler: up::DLSS, resolution: 8 };
        let chosen = snap_render(up::DLSS, 8);
        assert_eq!(auto_resolution_for(high, up::GAME, chosen), Some(12));
        assert_eq!(auto_resolution_for(high, up::DLSS, chosen), None, "DLSS chosen and running: as it is");
        assert_eq!(auto_resolution_for(high, up::DLSS, 12), Some(chosen), "DLSS running again at the tier's own");
        assert_eq!(tune_step(up::GAME, 12, 1), 9, "tuning's first down-step from 100 % is 75 %");
        assert_eq!(auto_resolution_for(high, up::GAME, tune_step(up::GAME, 12, 1)), None, "a step the tuning made");
        assert_eq!(step(up::GAME, 12, 1), 10, "manual Game's own step from 100 % lands on 83 %");
        assert_eq!(auto_resolution_for(high, up::GAME, step(up::GAME, 12, 1)), None, "manual 83 % is also left alone");
        // (Low with FSR 4 Performance 50 % (6/12), the game's own runs: Low's own 75 % (9/12))
        let low = AutoChoice { tier: 2, upscaler: up::FSR4, resolution: 6 };
        assert_eq!(auto_resolution_for(low, up::GAME, snap_render(up::FSR4, 6)), Some(9));
        let own = AutoChoice { tier: 3, upscaler: up::GAME, resolution: 0 };
        assert_eq!(auto_resolution_for(own, up::GAME, 12), None, "the game's own chosen: as it is");
        // (an integrated GPU beside 4 threads: Off at 33% (4/12), the tuning stepped it to 50% (6/12): not undone as a fallback)
        let off = AutoChoice { tier: 1, upscaler: up::OFF, resolution: 4 };
        assert_eq!(auto_resolution_for(off, up::OFF, 6), None, "Off chosen, tuned up to 50%: kept");
        assert_eq!(auto_resolution_for(off, up::OFF, 4), None, "Off chosen at 33%: as it is");
    }

    #[test]
    fn autos_tuning_steps_at_most_twice_and_never_back_up() {
        let mut t = Tuning::default();
        // (the game's own at 100 % (12/12): frames missed with the GPU the cause -> 75 % (9/12), then 67 % (8/12) in two steps)
        assert_eq!(auto_tune(Load::Over, up::GAME, 12, &mut t), Some(Tuned::Step(9)));
        assert_eq!((t.steps, t.went_down), (1, true));
        assert_eq!(auto_tune(Load::Over, up::GAME, 9, &mut t), Some(Tuned::Step(8)), "second step reaches 67 %");
        assert_eq!(auto_tune(Load::Room, up::GAME, 8, &mut t), Some(Tuned::Settled), "after a step down, never up");
        // (starting from manual 83 % (10/12) still steps down to 75 % -> 67 % and up to 100 %)
        let mut t = Tuning::default();
        assert_eq!(auto_tune(Load::Over, up::GAME, 10, &mut t), Some(Tuned::Step(9)));
        assert_eq!(auto_tune(Load::Over, up::GAME, 9, &mut t), Some(Tuned::Step(8)));
        let mut t = Tuning::default();
        assert_eq!(
            auto_tune(Load::Room, up::GAME, 9, &mut t),
            Some(Tuned::Step(12)),
            "room: one step heavier to 100 %"
        );
        assert_eq!(auto_tune(Load::Room, up::GAME, 12, &mut t), Some(Tuned::Settled), "at the best step: no further");
        let mut t = Tuning::default();
        assert_eq!(
            auto_tune(Load::Room, up::DLSS, 8, &mut t),
            Some(Tuned::Settled),
            "DLSS's best is Quality, never Native"
        );
        let mut t = Tuning { steps: AUTO_MAX_STEPS, went_down: true };
        assert_eq!(auto_tune(Load::Over, up::GAME, 8, &mut t), Some(Tuned::Settled), "two steps: no third");
        let mut t = Tuning::default();
        assert_eq!(
            auto_tune(Load::CpuBound, up::GAME, 12, &mut t),
            Some(Tuned::CpuBound),
            "the CPU holds it: nothing changed"
        );
        assert_eq!(t.steps, 0);
        assert_eq!(auto_tune(Load::Over, up::GAME, 6, &mut t), Some(Tuned::Settled), "no lighter step left: kept");
        assert_eq!(auto_tune(Load::Over, up::DLSS, 0, &mut t), None, "Auto's dynamic share: no steps");
        // (DLSS / FSR 4 / XeSS keep their 4-step Auto tuning ladder separate from the manual 92/83/75% stops:
        // an overload verdict from a saved 92% (11/12) moves straight to Quality 67% (8/12))
        let mut dlss_t = Tuning::default();
        assert_eq!(auto_tune(Load::Over, up::DLSS, 11, &mut dlss_t), Some(Tuned::Step(8)));
        assert_eq!(auto_tune(Load::Over, up::DLSS, 8, &mut dlss_t), Some(Tuned::Step(7)));
        assert_eq!(Tuning::parse("2,1"), Tuning { steps: 2, went_down: true });
        assert_eq!(Tuning::parse(""), Tuning::default());
        assert_eq!(Tuning { steps: 1, went_down: false }.text(), "1,0");
    }

    #[test]
    fn a_low_spec_start_leaves_the_preset() {
        let low = low_spec_lines(up::GAME, |_| true);
        assert!(
            low.contains(&("resolution", 6)) && low.contains(&("memory_budget", 1)) && low.contains(&("upscaling", 0))
        );
        assert!(low.iter().all(|l| l.0 != "quality_preset"), "a low-spec start leaves the preset");
    }

    #[test]
    fn only_minimum_sets_the_handheld_profile() {
        let handheld: Vec<i64> = (1..AUTO_PRESET)
            .filter(|&p| preset_lines(p, up::GAME, |_| true, AutoChoice::default()).contains(&("handheld_profile", 1)))
            .collect();
        assert_eq!(handheld, [1]);
    }

    #[test]
    fn a_preset_snaps_its_resolution_to_the_upscaler() {
        let all = |_: &str| true;
        let none = |_: &str| false;
        // (Minimum's 50% (6/12) snaps directly; Balanced/High/Ultra cap 100% -> 92% (11/12) on Native-AA engines to match main)
        assert_eq!(preset_lines(1, up::DLSS, all, AutoChoice::default())[0], ("resolution", 6));
        assert_eq!(preset_lines(3, up::DLSS, all, AutoChoice::default())[0], ("resolution", 11));
        assert_eq!(preset_lines(3, up::FSR4, all, AutoChoice::default())[0], ("resolution", 11));
        assert_eq!(preset_lines(3, up::XESS, all, AutoChoice::default())[0], ("resolution", 11));
        assert_eq!(preset_lines(3, up::FSR3, all, AutoChoice::default())[0], ("resolution", 12));
        assert_eq!(preset_lines(3, up::GAME, all, AutoChoice::default())[0], ("resolution", 12));
        assert_eq!(preset_lines(3, up::DLSS, none, AutoChoice::default())[0], ("resolution", 12), "DLSS not here");
        assert_eq!(preset_lines(0, 0, all, AutoChoice::default()), [("memory_budget", 0)]);
        let a = preset_lines(AUTO_PRESET, 0, all, AutoChoice { tier: 1, upscaler: up::DLSS, resolution: 4 });
        assert!(
            a.contains(&("dlss", up::DLSS)) && a.contains(&("upscaling", 0)) && a.contains(&("handheld_profile", 0))
        );
        assert!(a.contains(&("resolution", 4)) && a.contains(&("memory_budget", 1)));
        assert!(preset_lines(AUTO_PRESET, 0, all, AutoChoice::default()).is_empty(), "no choice yet");
        assert_eq!(a[0], ("dlss", up::DLSS), "Auto's Upscaler first: the tier's Render resolution is snapped to it");
        for p in 0..=AUTO_PRESET {
            let auto = AutoChoice { tier: 3, upscaler: up::DLSS, resolution: 0 };
            assert!(
                preset_lines(p, 0, all, auto).iter().all(|l| l.0 != "output_res"),
                "{p}: no preset sets the Output resolution (read at the start, before the card is known)"
            );
        }
    }

    /// The settings a Quality preset sets (its columns, the Shadow resolution's Auto, the memory budget and the preset
    /// itself) turn the preset to Custom when they change, and every other saved setting is presetExempt and leaves it:
    /// but the Upscaler, which moves Render resolution to its own steps, so the preset's resolution may not hold.
    #[test]
    fn a_setting_no_preset_sets_leaves_the_preset_alone() {
        use api::settings::{SettingDecl, Store};
        let set: Vec<&str> =
            PRESET_KEYS.iter().copied().chain([SHADOW_RESOLUTION.0, "memory_budget", "quality_preset"]).collect();
        let decls: Vec<SettingDecl> =
            crate::options_store::area_decls().into_iter().filter(|d| d.store == Store::Options).collect();
        assert!(decls.len() >= 30, "{} saved settings", decls.len());
        for d in &decls {
            let wanted = !set.contains(&&*d.key) && d.key != "dlss";
            assert_eq!(d.preset_exempt, wanted, "{}: presetExempt", d.key);
        }
    }

    /// Frame generation, its multiplier, who makes the frames and the Game frame rate cap are no preset's: presetExempt,
    /// at once (no restart), and set by no preset's lines.
    #[test]
    fn presets_leave_frame_generation_and_the_frame_rate_cap() {
        let decls = crate::options_store::area_decls();
        for key in ["frame_generation", "frame_generation_multiplier", "frame_generation_by", "frame_rate_cap"] {
            let d = decls.iter().find(|d| d.key == key).unwrap_or_else(|| panic!("{key} declared"));
            assert!(d.preset_exempt && !d.restart, "{key}: a row a preset leaves alone, at once");
            for p in 0..=5 {
                assert!(
                    preset_lines(p, 0, |_| true, AutoChoice::default()).iter().all(|l| l.0 != key),
                    "{p} sets {key}"
                );
            }
            let auto = AutoChoice { tier: 3, upscaler: 1, resolution: 2 };
            assert!(preset_lines(AUTO_PRESET, 1, |_| true, auto).iter().all(|l| l.0 != key), "Auto sets {key}");
        }
        assert_eq!(decls.iter().find(|d| d.key == "frame_rate_cap").map(|d| &*d.label), Some("Game frame rate cap"));
    }
}
