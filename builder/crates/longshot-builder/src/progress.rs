//! What a person sees of a build (output.rs): one small seam, [`UserUi`], that the build's view ([`BuildView`]: its
//! stages, how far, the time left), its errors and its end go through: the builder's windows (after.rs's `Windows`), or
//! [`Stderr`], the steps on stderr and an error in the system's message box (play.rs's `say`).

use build_core::report::{Event, Stage};
use std::time::{Duration, Instant};

/// A person's view of a build: its step and how far it is, an error, its end.
pub trait UserUi: Send {
    /// The step's sentence and how far the whole build is (0 to 1).
    fn step(&mut self, text: &str, fraction: f64);
    /// The whole view of a build ([`BuildView`]): the stages, the time left. Its step and fraction where only those show.
    fn show(&mut self, p: &ui::Progress) {
        self.step(&p.step, p.fraction.max(0.0));
    }
    /// The build stopped: why, for the player.
    fn error(&mut self, text: &str);
    /// The build is done.
    fn done(&mut self);
}

/// The stages a build's view lists, in order: each one's name, and its name while it goes on (the launcher's
/// forecast.rs STAGES and ACTIVE_LABELS).
const STAGES: [(Stage, &str, &str); 5] = [
    (Stage::Read, "Read your game files", "Reading your game files"),
    (Stage::Lift, "Translate the game to PC code", "Translating the game to PC code"),
    (Stage::Compile, "Compile", "Compiling"),
    (Stage::Finish, "Put the game together", "Putting the game together"),
    (Stage::Shaders, "Prepare the shaders", "Preparing shaders"),
];

/// The time left is said only once the plan has gone on this long (the launcher's ETA_WARMUP), unless the builder
/// says its estimate holds from the start (`eta_deferred`).
const ETA_WARMUP: Duration = Duration::from_secs(10);

/// A stage as the view has seen it.
#[derive(Clone, Default)]
struct Sample {
    start: Option<Instant>,
    took: Duration,
    fraction: f64,
    done: bool,
}

/// A build's view as the Longshot Launcher's progress page shows it (its forecast.rs, for a builder with a plan): each
/// stage's row (✓ done in its time, ● going on with its percent, ○ to come) and ring, the whole build's fraction, the
/// time left from the builder's own estimate (`build_progress`'s seconds).
pub struct BuildView {
    full: bool,
    launching: bool,
    samples: [Sample; 5],
    current: Option<usize>,
    shaders: bool,
    step: String,
    fraction: f64,
    planned_at: Option<Instant>,
    eta_deferred: bool,
    until: Option<Instant>,
    done: bool,
}

impl BuildView {
    /// A view of a build: `full`, the builder window's page (a first build), else the small window's bar; `launching`,
    /// the game starts after it (play), not a build alone (`build`).
    pub fn new(full: bool, launching: bool) -> BuildView {
        BuildView {
            full,
            launching,
            samples: Default::default(),
            current: None,
            shaders: true,
            step: String::new(),
            fraction: -1.0,
            planned_at: None,
            eta_deferred: false,
            until: None,
            done: false,
        }
    }

    /// An event of the build, at `now`: whether the view changed.
    pub fn observe(&mut self, event: &Event, now: Instant) -> bool {
        let index = |stage: &Stage| STAGES.iter().position(|(s, _, _)| s == stage);
        match event {
            Event::Stage { stage, text } => {
                self.step = text.clone();
                if let Some(i) = index(stage)
                    && self.current != Some(i)
                {
                    self.close_current(now);
                    for prior in &mut self.samples[..i] {
                        prior.done = true;
                    }
                    self.current = Some(i);
                    self.samples[i] = Sample { start: Some(now), ..Sample::default() };
                }
            }
            Event::Progress { stage, fraction, .. } => match index(stage) {
                Some(i) if self.current == Some(i) => {
                    let s = &mut self.samples[i];
                    s.fraction = s.fraction.max(fraction.clamp(0.0, 1.0));
                }
                _ => return false,
            },
            Event::BuildPlan { stages, eta_deferred, .. } => {
                self.planned_at = Some(now);
                self.eta_deferred = *eta_deferred;
                self.shaders = stages.contains(&Stage::Shaders);
            }
            Event::BuildProgress { fraction, seconds } => {
                self.fraction = fraction.clamp(0.0, 1.0);
                self.until = seconds.filter(|s| *s > 0).and_then(|s| now.checked_add(Duration::from_secs(s)));
            }
            Event::Done { .. } => {
                self.close_current(now);
                self.done = true;
            }
            _ => return false,
        }
        true
    }

    fn close_current(&mut self, now: Instant) {
        if let Some(i) = self.current.take() {
            let s = &mut self.samples[i];
            s.took += now.saturating_duration_since(s.start.take().unwrap_or(now));
            s.done = true;
        }
    }

    /// The view at `now`.
    pub fn view(&self, now: Instant) -> ui::Progress {
        let mut rows = Vec::new();
        let mut rings = Vec::new();
        for (i, s) in self.samples.iter().enumerate().filter(|(i, _)| *i != 4 || self.shaders) {
            let active = self.current == Some(i) && !s.done;
            let marker = if s.done {
                "✓"
            } else if active {
                "●"
            } else {
                "○"
            };
            let detail = if s.done {
                format!("done in {}", duration(s.took))
            } else if active && s.fraction > 0.0 {
                format!("{:.0}%", (s.fraction * 100.0).min(99.0))
            } else {
                String::new()
            };
            rows.push(ui::StageRow {
                marker: marker.into(),
                title: (if active { STAGES[i].2 } else { STAGES[i].1 }).into(),
                detail,
            });
            rings.push(if s.done { 1.0 } else { s.fraction as f32 });
        }
        let eta = self
            .planned_at
            .filter(|at| self.eta_deferred || now.saturating_duration_since(*at) >= ETA_WARMUP)
            .and(self.until)
            .map(|until| until.saturating_duration_since(now))
            .filter(|left| left.as_secs() > 0)
            .map(|left| format!("About {} remaining", duration(left)))
            .unwrap_or_default();
        ui::Progress {
            full: self.full,
            step: self.step.clone(),
            fraction: self.fraction,
            rows,
            rings,
            eta,
            done: self.done,
            launching: self.launching,
        }
    }
}

/// A time as the view says it: `42s`, `4m 05s` (the launcher's).
fn duration(d: Duration) -> String {
    let n = d.as_secs_f64().round() as u64;
    if n < 60 { format!("{n}s") } else { format!("{}m {:02}s", n / 60, n % 60) }
}

/// [`UserUi`] on stderr: a line each time the step or the whole percent changes; an error in a message box.
#[derive(Default)]
pub struct Stderr {
    last: Option<(String, u32)>,
}

impl Stderr {
    /// The line said for a step and a fraction, when it differs from the last one said.
    fn line(&mut self, text: &str, fraction: f64) -> Option<String> {
        let pct = (fraction.clamp(0.0, 1.0) * 100.0).floor() as u32;
        let now = (text.to_string(), pct);
        if self.last.as_ref() == Some(&now) {
            return None;
        }
        self.last = Some(now);
        Some(format!("longshot: {text} ({pct} %)"))
    }
}

impl UserUi for Stderr {
    fn step(&mut self, text: &str, fraction: f64) {
        if let Some(line) = self.line(text, fraction) {
            eprintln!("{line}");
        }
    }

    fn error(&mut self, text: &str) {
        crate::play::say(text, true, true);
    }

    fn done(&mut self) {}
}

/// The person's view for this run.
pub fn open() -> Box<dyn UserUi> {
    if crate::output::chosen().windows() {
        return Box::new(crate::after::Windows);
    }
    Box::new(Stderr::default())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_view_lists_each_stage_its_ring_and_the_time_left_after_the_warmup() {
        let t = Instant::now();
        let at = |s: u64| t + Duration::from_secs(s);
        let mut v = BuildView::new(true, true);
        let plan =
            Event::BuildPlan { stages: vec![Stage::Read, Stage::Compile], eta_deferred: false, shaders_cached: false };
        v.observe(&plan, t);
        v.observe(&Event::Stage { stage: Stage::Read, text: "Reading your game files".into() }, t);
        v.observe(&Event::BuildProgress { fraction: 0.1, seconds: Some(300) }, at(1));
        let p = v.view(at(1));
        assert_eq!(p.rows.len(), 4, "no shaders in the plan");
        assert_eq!((p.rows[0].marker.as_str(), p.rows[0].title.as_str()), ("●", "Reading your game files"));
        assert_eq!((p.rows[1].marker.as_str(), p.rows[1].title.as_str()), ("○", "Translate the game to PC code"));
        assert_eq!(p.eta, "", "the warmup");
        assert_eq!(v.view(at(10)).eta, "About 4m 51s remaining");
        v.observe(&Event::Progress { stage: Stage::Compile, fraction: 0.5, overall: 0.3 }, at(20));
        assert_eq!(v.view(at(20)).rows[2].detail, "", "not the stage going on");
        v.observe(&Event::Stage { stage: Stage::Compile, text: "Compiling the game".into() }, at(72));
        v.observe(&Event::Progress { stage: Stage::Compile, fraction: 0.5, overall: 0.3 }, at(80));
        let p = v.view(at(80));
        assert_eq!(p.rows[0].detail, "done in 1m 12s");
        assert_eq!(p.rows[1].marker, "✓", "a stage passed over is done");
        assert_eq!((p.rows[2].title.as_str(), p.rows[2].detail.as_str()), ("Compiling", "50%"));
        assert_eq!(p.rings[..3], [1.0, 1.0, 0.5]);
        assert!(!p.done);
        let done = Event::Done { folder: "/g".into(), seconds: 90.0, compile_seconds: 18.0, previous_seconds: None };
        v.observe(&done, at(90));
        let p = v.view(at(90));
        assert!(p.done && p.rows[2].detail == "done in 18s");
    }

    #[test]
    fn stderr_says_each_change_once() {
        let mut s = Stderr::default();
        assert_eq!(s.line("Compiling the game", 0.561).as_deref(), Some("longshot: Compiling the game (56 %)"));
        assert_eq!(s.line("Compiling the game", 0.569), None, "the same percent");
        assert_eq!(s.line("Compiling the game", 0.575).as_deref(), Some("longshot: Compiling the game (57 %)"));
        assert_eq!(s.line("Preparing the shaders", 0.575).as_deref(), Some("longshot: Preparing the shaders (57 %)"));
    }
}
