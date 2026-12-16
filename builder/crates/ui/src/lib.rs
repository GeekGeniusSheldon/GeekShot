//! The builder's windows, shown to a person (the builder's output with no `--output`, when a desktop is there): the
//! first run's setup (the game's .nup and the optional modules), a build's progress, an error, the crash window and its
//! pages. Slint with only its winit back end and its software renderer (no Qt, no GPU: a crash may have been the
//! GPU's), the Longshot Launcher's fonts embedded (Longshot Display, Atkinson Hyperlegible Next), drawn as the launcher's
//! redesign (ui/windows.slint).
//!
//! The windows live on a thread of their own, which runs Slint's event loop (Slint's winit back end lets it run off the
//! main thread on Linux and Windows); [`Ui`] is a handle any thread calls. Nothing opens until a window is needed:
//!
//! - [`Ui::step`] shows the window's progress page only once a build has gone on for [`PROGRESS_AFTER`] (a quick update
//!   flashes nothing); [`Ui::done`] closes it, as soon as the game is started.
//! - [`Ui::page`], [`Ui::error`], [`Ui::crash_window`], [`Ui::setup`] wait for the player.
//! - A window that can't open (no display; winit fails) is [`NoWindow`]: the caller says it in text instead (and keeps
//!   a crash record for the next start).
//!
//! Keys held or mashed as a page appears press nothing: a key's repeat, and any key or click in a page's first
//! [`PAGE_GUARD`], are ignored.

use crash::flow::{Choice, Desk, Page, Pages};
use std::path::PathBuf;
use std::sync::mpsc;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

/// The windows ui/windows.slint makes (compiled by build.rs).
#[allow(missing_docs, clippy::all)]
mod windows {
    slint::include_modules!();
}
use slint::ComponentHandle;
use windows::{FoundCopy, ModuleItem, PageWindow, ProgressWindow, SetupWindow, StageRow as StageLine};

pub mod discover;

/// How long a build goes on before its progress window shows.
pub const PROGRESS_AFTER: Duration = Duration::from_millis(500);
/// A page's first moments, in which no key or click counts.
pub const PAGE_GUARD: Duration = Duration::from_millis(400);

/// A question for the player ([`Ui::confirm`]): what is asked, the facts the answer should rest on, and the two answers.
#[derive(Clone, Copy, Debug)]
pub struct Confirm<'a> {
    /// The window's title.
    pub title: &'a str,
    /// The question, a paragraph each.
    pub lines: &'a [&'a str],
    /// What the player decides by, name and value: the mod, its source, its code's hash, the permissions asked.
    pub facts: &'a [(&'a str, &'a str)],
    /// The button that says yes.
    pub accept: &'a str,
    /// The button that says no.
    pub decline: &'a str,
}

impl Confirm<'_> {
    /// The facts as the window shows them, one a line, their values aligned.
    pub fn block(&self) -> String {
        let width = self.facts.iter().map(|(k, _)| k.chars().count()).max().unwrap_or(0);
        self.facts
            .iter()
            .map(|(k, v)| format!("{k}{}  {v}", " ".repeat(width - k.chars().count())))
            .collect::<Vec<_>>()
            .join("\n")
    }
}

/// An optional module the setup offers ([`Ui::setup`]).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Module {
    /// Its name on the command line (`dlss`, `fsr4`, `xess`): what [`SetupAnswer::modules`] lists.
    pub key: String,
    /// Its name for the player (`NVIDIA DLSS`).
    pub name: String,
    /// What it is, in a sentence or two.
    pub blurb: String,
    /// What enabling it accepts (its vendor's licence, said); empty when it needs none.
    pub licence: String,
    /// The licence's page.
    pub url: String,
    /// Enabled when the setup opens.
    pub on: bool,
}

/// The builder's check of a copy of the game ([`Setup::check`]): its refusal, said to the player.
pub type CopyCheck = fn(&std::path::Path) -> Result<(), String>;

/// What the setup shows ([`Ui::setup`]).
#[derive(Clone, Debug, Default)]
pub struct Setup {
    /// The optional modules, in their order.
    pub modules: Vec<Module>,
    /// NVIDIA Streamline's Frame Generation, offered in DLSS's dialog (Windows): what enabling it accepts; None when
    /// not offered.
    pub streamline: Option<String>,
    /// Where the game is built.
    pub folder: String,
    /// The space free there, said (`212 GiB free`), and whether it is less than a first build needs.
    pub free: String,
    /// The space free is less than a first build needs.
    pub free_low: bool,
    /// The builder's version, as the header and the side card show it.
    pub version: String,
    /// Streamline enabled when the setup opens (with DLSS).
    pub streamline_on: bool,
    /// The modules are the version's own (a launcher's installation): shown as they are, not chosen here.
    pub modules_locked: bool,
    /// Said under the copy when the setup opens: why it is asked again.
    pub note: String,
    /// The builder's check of a chosen copy (the profile's game must be one): its refusal said, the setup kept open.
    pub check: Option<CopyCheck>,
    /// The window goes on to a first build's progress page once answered (the first run); else it closes (a copy
    /// chosen again: the build that follows is a rebuild, its small window).
    pub goes_on: bool,
}

/// What the player set up.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct SetupAnswer {
    /// The copy of the game: a .nup, or a dump folder.
    pub game: PathBuf,
    /// The modules enabled (their keys).
    pub modules: Vec<String>,
    /// The modules whose licence the player accepted in this setup (each turned on in its dialog).
    pub accepted: Vec<String>,
    /// What the player changed in this setup, a module at a time (its key, on or off; the last change of each): only
    /// these go into the profile, the rest kept as the profile has them.
    pub edits: Vec<(String, bool)>,
    /// Streamline enabled (only with `dlss`).
    pub streamline: bool,
    /// Streamline turned on or off in this setup (None: left as it was).
    pub streamline_edit: Option<bool>,
    /// Streamline's licence accepted in this setup (turned on in DLSS's dialog).
    pub streamline_accepted: bool,
}

/// A stage of a build as the progress page lists it.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct StageRow {
    /// ✓ done, ● going on, ○ to come.
    pub marker: String,
    /// What it does (`Compiling` while it goes on, `Compile` otherwise).
    pub title: String,
    /// Its percent while it goes on, its time once done (`done in 1m 12s`).
    pub detail: String,
}

/// A build's progress as the windows show it ([`Ui::progress`]).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Progress {
    /// The builder window's page (a first build) rather than the small window (a rebuild).
    pub full: bool,
    /// What it does now, in a sentence (the small window's).
    pub step: String,
    /// How far the whole build is, 0 to 1; below 0 not known yet.
    pub fraction: f64,
    /// The stages, in order.
    pub rows: Vec<StageRow>,
    /// Each row's stage, how far (0 to 1): its ring.
    pub rings: Vec<f32>,
    /// The time left, said (`About 4m 10s remaining`); empty while it is estimated.
    pub eta: String,
    /// Every stage done: the game starts.
    pub done: bool,
    /// The game starts when it is done (play), not a build alone (`build`).
    pub launching: bool,
}

/// No window could open (no display, or the windowing system refused): say it in text instead.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct NoWindow(pub String);

impl std::fmt::Display for NoWindow {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "no window could open: {}", self.0)
    }
}

impl std::error::Error for NoWindow {}

/// The windows, on the UI thread.
struct Windows {
    /// The builder's window: the setup, then a first build's progress.
    main: SetupWindow,
    /// A rebuild's small window.
    progress: ProgressWindow,
    page: PageWindow,
}

/// What the setup does with the builder's check of a copy, on the UI thread (its ticket: [`CHECK_TICKET`]).
type Checked = Box<dyn Fn(PathBuf, Result<(), String>, u64)>;

thread_local! {
    /// The setup's check now asked for: each Build press and each copy chosen takes the next, so the answer of a check
    /// of an earlier copy, or of an earlier press, counts for nothing.
    static CHECK_TICKET: std::cell::Cell<u64> = const { std::cell::Cell::new(0) };
    /// The setup's answer to a check of the copy (the setup that asked it: replaced by the next setup).
    static CHECKED: std::cell::RefCell<Option<Checked>> = const { std::cell::RefCell::new(None) };
    /// The copy chosen in the setup, its path as the system gave it.
    static CHOSEN: std::cell::RefCell<Option<PathBuf>> = const { std::cell::RefCell::new(None) };
    /// What closing the window does while it shows the setup (its answer: none).
    static SETUP_CLOSED: std::cell::RefCell<Option<Box<dyn Fn()>>> = const { std::cell::RefCell::new(None) };
    static WINDOWS: std::cell::RefCell<Option<Windows>> = const { std::cell::RefCell::new(None) };
}

fn with<R>(f: impl FnOnce(&Windows) -> R) -> Option<R> {
    WINDOWS.with(|w| w.borrow().as_ref().map(f))
}

/// What Cancel in the progress window does.
type Cancel = Arc<dyn Fn() + Send + Sync>;

#[derive(Default)]
struct State {
    /// The UI thread: started, or why it could not be.
    started: Option<Result<(), NoWindow>>,
    /// The build's first step (the progress window's clock).
    first_step: Option<Instant>,
    /// The build is done: the progress window closed, not shown again.
    done: bool,
    /// The progress goes on the builder window's page (a first build, or the setup went on to it), not the small one.
    full: bool,
    /// The last line said in text (when there is no window).
    said: Option<(String, u32)>,
    /// Counts each end of a build's progress (done, a page over it): a show asked for before it is not made.
    epoch: u64,
    /// The builder's version, for the windows' header: given before any window is needed, applied when they are made.
    version: String,
    /// The UI thread, joined by [`Ui::close`].
    thread: Option<std::thread::JoinHandle<()>>,
}

/// The builder's windows: a handle, cheap to clone, any thread's.
#[derive(Clone)]
pub struct Ui {
    state: Arc<Mutex<State>>,
    cancel: Arc<Mutex<Cancel>>,
}

impl Default for Ui {
    fn default() -> Ui {
        Ui::new()
    }
}

/// What the program does before Cancel's default ends it ([`before_cancel_exit`]).
static BEFORE_EXIT: std::sync::OnceLock<fn()> = std::sync::OnceLock::new();

/// `f` run by Cancel's default (the progress window's Cancel and close) once its windows are gone, before the process
/// exits: an exit runs no destructor, so what a build cleans up on its way out (the builder's: the shader preparation
/// beside the compile, its staging folder) is done here. Set once; a later call changes nothing.
pub fn before_cancel_exit(f: fn()) {
    let _ = BEFORE_EXIT.set(f);
}

/// Cancel's default, as Ctrl-C stops a build: the builder ends at once (its children with it: build_core's child.rs),
/// exit status 130, once [`before_cancel_exit`]'s cleanup is done.
fn cancel_as_ctrl_c() {
    // (its windows let go first when on their thread, as Ui::close does before an exit)
    WINDOWS.with(|w| drop(w.borrow_mut().take()));
    if let Some(f) = BEFORE_EXIT.get() {
        f();
    }
    std::process::exit(130);
}

impl Ui {
    /// The windows, none open yet.
    pub fn new() -> Ui {
        Ui { state: Arc::default(), cancel: Arc::new(Mutex::new(Arc::new(cancel_as_ctrl_c))) }
    }

    /// The windows, the UI thread started now: Err when no window can open.
    pub fn open() -> Result<Ui, NoWindow> {
        let ui = Ui::new();
        ui.start()?;
        Ok(ui)
    }

    /// What Cancel in the progress window (or closing it) does, instead of ending the builder at once.
    pub fn on_cancel(&self, f: impl Fn() + Send + Sync + 'static) {
        *self.cancel.lock().unwrap_or_else(|e| e.into_inner()) = Arc::new(f);
    }

    fn start(&self) -> Result<(), NoWindow> {
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if let Some(r) = &st.started {
            return r.clone();
        }
        let (tx, rx) = mpsc::channel();
        let cancel = self.cancel.clone();
        let spawned = std::thread::Builder::new().name("ui".into()).spawn(move || ui_thread(tx, cancel));
        let r = match spawned {
            Ok(handle) => {
                st.thread = Some(handle);
                rx.recv().unwrap_or_else(|_| Err(NoWindow("the window thread stopped".into())))
            }
            Err(e) => Err(NoWindow(e.to_string())),
        };
        st.started = Some(r.clone());
        if r.is_ok() {
            let version = st.version.clone();
            let _ = slint::invoke_from_event_loop(move || {
                with(|w| w.main.set_version(version.into()));
            });
        }
        r
    }

    /// The windows closed and the UI thread ended, before the program exits: a process that exits while that thread
    /// still handles an event (the pointer over a window: the cursor set through libXcursor on X11) can crash in the
    /// windowing system's exit handlers. Waits at most a second; nothing when no window was ever needed.
    pub fn close(&self) {
        let thread = {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            st.done = true;
            st.epoch += 1;
            st.thread.take()
        };
        let Some(thread) = thread else { return };
        let _ = slint::invoke_from_event_loop(|| {
            WINDOWS.with(|w| drop(w.borrow_mut().take()));
            let _ = slint::quit_event_loop();
        });
        let until = Instant::now() + Duration::from_secs(1);
        while !thread.is_finished() && Instant::now() < until {
            std::thread::sleep(Duration::from_millis(10));
        }
        if thread.is_finished() {
            let _ = thread.join();
        }
    }

    /// Whether windows can open (the UI thread started, or starts now).
    pub fn available(&self) -> bool {
        self.start().is_ok()
    }

    /// The build's step and how far the whole build is (0 to 1), in the small window ([`Ui::progress`]).
    pub fn step(&self, text: &str, fraction: f64) {
        self.progress(&Progress { step: text.into(), fraction, ..Progress::default() });
    }

    /// A build's progress: `full`, the builder window's progress page (a first build: the stages' rings and list, the
    /// time left), else the small window of one bar (a rebuild); the builder window's page whatever `full` says once
    /// the setup went on to it. Shown once the build has gone on for [`PROGRESS_AFTER`] since its first step; with no
    /// window, a line on stderr each time the step or the whole percent changes.
    pub fn progress(&self, p: &Progress) {
        let (first, full, epoch) = {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            if st.done {
                return;
            }
            let first = st.first_step.is_none();
            st.first_step.get_or_insert_with(Instant::now);
            st.full |= p.full;
            (first, st.full, st.epoch)
        };
        if self.start().is_err() {
            self.say(&p.step, p.fraction);
            return;
        }
        let p = p.clone();
        let state = self.state.clone();
        let _ = slint::invoke_from_event_loop(move || {
            with(|w| {
                let fraction = p.fraction.clamp(-1.0, 1.0) as f32;
                if full {
                    let m = &w.main;
                    m.set_building(true);
                    m.set_fraction(fraction);
                    let rows: Vec<StageLine> = p
                        .rows
                        .iter()
                        .map(|r| StageLine {
                            marker: r.marker.as_str().into(),
                            title: r.title.as_str().into(),
                            detail: r.detail.as_str().into(),
                        })
                        .collect();
                    m.set_rows(std::rc::Rc::new(slint::VecModel::from(rows)).into());
                    m.set_rings(std::rc::Rc::new(slint::VecModel::from(p.rings.clone())).into());
                    m.set_eta(p.eta.as_str().into());
                    m.set_finished(p.done);
                    m.set_launching(p.launching);
                } else {
                    w.progress.set_step(p.step.as_str().into());
                    w.progress.set_fraction(fraction.max(0.0));
                }
            });
        });
        // (shown after a moment by a thread of its own, not a Slint timer: with no window open yet, winit on Wayland
        // runs no timer until something else wakes its loop)
        if first {
            // (still the same build's, and not over, when the window would show: checked again on the UI thread, where
            // done and a page hide it, so a show asked for before they come is never made after them)
            let current = move |state: &Arc<Mutex<State>>| {
                let st = state.lock().unwrap_or_else(|e| e.into_inner());
                !st.done && st.epoch == epoch
            };
            std::thread::spawn(move || {
                std::thread::sleep(PROGRESS_AFTER);
                if current(&state) {
                    let _ = slint::invoke_from_event_loop(move || {
                        if !current(&state) {
                            return;
                        }
                        with(|w| {
                            let shown = if full { w.main.window() } else { w.progress.window() };
                            let _ = shown.show();
                            // (its first frame asked for at once: shown from a later turn of the loop than its
                            // properties, a window on Wayland otherwise waits for a change that never comes)
                            shown.request_redraw();
                        });
                    });
                }
            });
        }
    }

    fn say(&self, text: &str, fraction: f64) {
        let pct = (fraction.clamp(0.0, 1.0) * 100.0).floor() as u32;
        let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
        let now = (text.to_string(), pct);
        if st.said.as_ref() != Some(&now) {
            eprintln!("longshot: {text} ({pct} %)");
            st.said = Some(now);
        }
    }

    /// The build is done (or the game starts): the progress window closes, and does not show again.
    pub fn done(&self) {
        let started = {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            st.done = true;
            st.epoch += 1;
            matches!(st.started, Some(Ok(())))
        };
        if started {
            let _ = slint::invoke_from_event_loop(|| {
                with(|w| {
                    let _ = w.main.hide();
                    let _ = w.progress.hide();
                });
            });
        }
    }

    /// A page, until a button is pressed (its index) or the window is closed (None). The progress window hides while
    /// it shows.
    pub fn page(&self, page: &Page) -> Result<Option<usize>, NoWindow> {
        let last = page.buttons.len().saturating_sub(1);
        self.page_with_keys(page, 0, last)
    }

    /// [`Ui::page`] with the buttons Enter and Escape press (their indexes), a click being the other way to one.
    fn page_with_keys(&self, page: &Page, enter: usize, escape: usize) -> Result<Option<usize>, NoWindow> {
        self.start()?;
        // (a page over a build's progress: a show of it asked for before is not made)
        self.state.lock().unwrap_or_else(|e| e.into_inner()).epoch += 1;
        let heading = {
            let t = page.title.strip_prefix("Longshot: ").unwrap_or(page.title);
            let mut c = t.chars();
            c.next().map(|f| f.to_uppercase().chain(c).collect::<String>()).unwrap_or_default()
        };
        let (title, text) = (page.title.to_string(), page.text.to_string());
        let block = page.block.unwrap_or("").to_string();
        let buttons: Vec<slint::SharedString> = page.buttons.iter().map(|b| (*b).into()).collect();
        let n = buttons.len();
        let (tx, rx) = mpsc::channel::<Option<usize>>();
        let r = slint::invoke_from_event_loop(move || {
            with(|w| {
                let _ = w.main.hide();
                let _ = w.progress.hide();
                let p = &w.page;
                p.set_window_title(title.into());
                p.set_heading(heading.into());
                p.set_text(text.into());
                p.set_block(block.into());
                p.set_mono_family(if cfg!(windows) { "Consolas" } else { "DejaVu Sans Mono" }.into());
                p.set_buttons(std::rc::Rc::new(slint::VecModel::from(buttons)).into());
                let shown = Instant::now();
                let ready = move || shown.elapsed() >= PAGE_GUARD;
                let (t1, t2, t3) = (tx.clone(), tx.clone(), tx);
                let answered = std::rc::Rc::new(std::cell::Cell::new(false));
                let (a1, a2, a3) = (answered.clone(), answered.clone(), answered);
                let weak = p.as_weak();
                let finish = move |weak: &slint::Weak<PageWindow>,
                                   tx: &mpsc::Sender<Option<usize>>,
                                   a: &std::cell::Cell<bool>,
                                   hit| {
                    if !a.replace(true) {
                        let _ = tx.send(hit);
                        if let Some(p) = weak.upgrade() {
                            let _ = p.hide();
                        }
                    }
                };
                let (w1, w2) = (weak.clone(), weak);
                p.on_pressed(move |i| {
                    if ready() {
                        finish(&w1, &t1, &a1, Some(i as usize));
                    }
                });
                p.on_key(move |k, repeat| {
                    if !repeat && ready() && n > 0 {
                        finish(&w2, &t2, &a2, Some(if k == 0 { enter } else { escape }));
                    }
                });
                p.window().on_close_requested(move || {
                    if !a3.replace(true) {
                        let _ = t3.send(None);
                    }
                    slint::CloseRequestResponse::HideWindow
                });
                let _ = p.show();
            });
        });
        r.map_err(|e| NoWindow(e.to_string()))?;
        let hit = rx.recv().map_err(|_| NoWindow("the window thread stopped".into()))?;
        Ok(hit)
    }

    /// A question the player answers in a window of the builder's own: true only when the player pressed the accept
    /// button (a click: Enter, Escape, closing the window and a key in the first [`PAGE_GUARD`] all decline). The one
    /// way anything the game asks for, such as trusting a mod's code or granting a permission, is granted: the game only
    /// asks, it never answers.
    pub fn confirm(&self, c: &Confirm) -> Result<bool, NoWindow> {
        let text = c.lines.join("\n\n");
        let block = c.block();
        let hit = self.page_with_keys(
            &Page {
                title: c.title,
                text: &text,
                block: (!block.is_empty()).then_some(block.as_str()),
                buttons: &[c.accept, c.decline],
            },
            1,
            1,
        )?;
        Ok(hit == Some(0))
    }

    /// An error, until the player closes it (Close).
    pub fn error(&self, text: &str) -> Result<(), NoWindow> {
        self.page(&Page { title: "Longshot: the game could not be built", text, block: None, buttons: &["Close"] })
            .map(|_| ())
    }

    /// The crash window and its pages ([`crash::flow::show`], with the desktop's clipboard, browser and curl): how it
    /// ended.
    pub fn crash_window(&self, shown: &crash::Shown) -> Result<Choice, NoWindow> {
        self.start()?;
        let mut pages = UiPages { ui: self, failed: None };
        let choice = crash::flow::show(shown, &mut pages, &mut Desk::system());
        match pages.failed {
            Some(e) => Err(e),
            None => Ok(choice),
        }
    }

    /// The first run's setup: the player's copy of the game (one the search found on this PC, or a file or a folder
    /// from the system's chooser) and the optional modules, each enabled in its dialog, which shows its licence first.
    /// Ok(None) when the player cancelled or closed it.
    pub fn setup(&self, ask: &Setup) -> Result<Option<SetupAnswer>, NoWindow> {
        self.start()?;
        let full_after_setup = Arc::downgrade(&self.state);
        let (tx, rx) = mpsc::channel::<Option<SetupAnswer>>();
        let ask = ask.clone();
        let (check, goes_on) = (ask.check, ask.goes_on);
        let r = slint::invoke_from_event_loop(move || {
            with(|w| {
                let p = &w.main;
                p.set_building(false);
                p.set_version(ask.version.as_str().into());
                p.set_note(ask.note.as_str().into());
                p.set_modules_locked(ask.modules_locked);
                p.set_checking(false);
                CHOSEN.with(|c| c.borrow_mut().take());
                p.set_path("".into());
                p.set_path_name("".into());
                p.set_picker_open(true);
                p.set_folder(ask.folder.as_str().into());
                p.set_free(ask.free.as_str().into());
                p.set_free_low(ask.free_low);
                p.set_dialog(-1);
                p.set_streamline_offered(ask.streamline.is_some());
                p.set_streamline_licence(ask.streamline.clone().unwrap_or_default().into());
                p.set_streamline(ask.streamline_on);
                let items: Vec<ModuleItem> = ask
                    .modules
                    .iter()
                    .map(|m| ModuleItem {
                        key: m.key.as_str().into(),
                        name: m.name.as_str().into(),
                        blurb: m.blurb.as_str().into(),
                        licence: m.licence.as_str().into(),
                        url: m.url.as_str().into(),
                        on: m.on,
                    })
                    .collect();
                let model = std::rc::Rc::new(slint::VecModel::from(items));
                p.set_modules(model.clone().into());
                let m1 = model.clone();
                let weak = p.as_weak();
                let w0 = weak.clone();
                // (what the player did in this setup: the licences accepted, whether anything changed)
                let edits = std::rc::Rc::new(std::cell::RefCell::new(SetupAnswer::default()));
                let e1 = edits.clone();
                p.on_accept_module(move |i, on, streamline| {
                    use slint::Model;
                    let (Some(mut item), Some(p)) = (m1.row_data(i as usize), w0.upgrade()) else { return };
                    let mut e = e1.borrow_mut();
                    let key = item.key.to_string();
                    if on != item.on {
                        e.edits.retain(|(k, _)| *k != key);
                        e.edits.push((key.clone(), on));
                    }
                    if on && !item.on && !item.licence.is_empty() {
                        e.accepted.push(key);
                    }
                    item.on = on;
                    // (Streamline goes with DLSS: its licence accepted when this dialog turned it on)
                    if item.key == "dlss" {
                        let streamline = on && streamline;
                        if streamline != p.get_streamline() {
                            e.streamline_edit = Some(streamline);
                            e.streamline_accepted |= streamline;
                        }
                        p.set_streamline(streamline);
                    }
                    m1.set_row_data(i as usize, item);
                });
                p.on_open_url(|url| open_url(url.as_str()));
                // (the search, in the background: the window stays live while drives are read)
                let search = {
                    let weak = weak.clone();
                    move || {
                        let Some(p) = weak.upgrade() else { return };
                        if p.get_searching() {
                            return;
                        }
                        p.set_searching(true);
                        let weak = weak.clone();
                        std::thread::spawn(move || {
                            let copies: Vec<FoundCopy> = discover::game_copies()
                                .iter()
                                .map(|c| FoundCopy {
                                    path: c.display().to_string().into(),
                                    name: discover::name(c).into(),
                                    folder: c.is_dir(),
                                })
                                .collect();
                            let _ = weak.upgrade_in_event_loop(move |p| {
                                p.set_found(std::rc::Rc::new(slint::VecModel::from(copies)).into());
                                p.set_searching(false);
                            });
                        });
                    }
                };
                search();
                p.on_search(search);
                p.on_choose(|path| {
                    let typed = PathBuf::from(path.as_str().trim().trim_matches('"'));
                    with(|w| choose(&w.main, typed));
                });
                p.on_browse(move |folder| {
                    std::thread::spawn(move || {
                        let d = rfd::FileDialog::new();
                        let chosen = if folder {
                            d.set_title("Choose the folder of your copy (romfs and exefs in it)").pick_folder()
                        } else {
                            d.set_title("Choose your game file")
                                .add_filter("Game file (.nup, .nx)", &["nup", "nx"])
                                .pick_file()
                        };
                        if let Some(c) = chosen {
                            let _ = slint::invoke_from_event_loop(move || {
                                with(|w| choose(&w.main, c));
                            });
                        }
                    });
                });
                let shown = Instant::now();
                let answered = std::rc::Rc::new(std::cell::Cell::new(false));
                let (a1, a2) = (answered.clone(), answered.clone());
                let (t1, t2) = (tx.clone(), tx);
                // (the answer, once the copy passed the builder's check: the window goes on to the progress page, or
                // closes for a copy chosen again)
                let finish: std::rc::Rc<dyn Fn(PathBuf)> = {
                    let (weak, answered, tx) = (weak.clone(), answered, t1.clone());
                    std::rc::Rc::new(move |path: PathBuf| {
                        use slint::Model;
                        let Some(p) = weak.upgrade() else { return };
                        if answered.replace(true) {
                            return;
                        }
                        let modules: Vec<String> = model.iter().filter(|m| m.on).map(|m| m.key.to_string()).collect();
                        let streamline = p.get_streamline() && modules.iter().any(|m| m == "dlss");
                        let answer = SetupAnswer { game: path, modules, streamline, ..edits.borrow().clone() };
                        if !goes_on {
                            // (a copy chosen again: the window closes, and what follows shows as it would have)
                            let _ = p.hide();
                            let _ = tx.send(Some(answer));
                            return;
                        }
                        // (the same window goes on to the build's progress, set before the answer goes: the builder
                        // checks the game, then builds it or starts it, and the window closes as the game starts)
                        if let Some(st) = full_after_setup.upgrade() {
                            st.lock().unwrap_or_else(|e| e.into_inner()).full = true;
                        }
                        p.set_fraction(-1.0);
                        p.set_rows(std::rc::Rc::new(slint::VecModel::<StageLine>::default()).into());
                        p.set_rings(std::rc::Rc::new(slint::VecModel::<f32>::default()).into());
                        p.set_eta("".into());
                        p.set_finished(false);
                        p.set_building(true);
                        let _ = tx.send(Some(answer));
                    })
                };
                // (the check's answer, back on this thread: dropped when the setup was answered or closed meanwhile)
                CHECKED.with(|c| {
                    let (weak, finish, answered) = (weak.clone(), finish.clone(), a2.clone());
                    *c.borrow_mut() = Some(Box::new(move |path: PathBuf, verdict: Result<(), String>, ticket: u64| {
                        let Some(p) = weak.upgrade() else { return };
                        // (another copy chosen, or another press, since: not this check's answer to give)
                        if ticket != CHECK_TICKET.with(|t| t.get()) {
                            return;
                        }
                        p.set_checking(false);
                        if answered.get() {
                            return;
                        }
                        match verdict {
                            Ok(()) => finish(path),
                            Err(why) => {
                                p.set_note(why.into());
                                p.set_picker_open(true);
                            }
                        }
                    }))
                });
                let w1 = weak;
                p.on_done(move |ok| {
                    let Some(p) = w1.upgrade() else { return };
                    if shown.elapsed() < PAGE_GUARD || a1.get() {
                        return;
                    }
                    // (Cancel answers at once, a check under way or not: its answer is then dropped)
                    if !ok {
                        a1.set(true);
                        let _ = t1.send(None);
                        let _ = p.hide();
                        return;
                    }
                    if p.get_checking() {
                        return;
                    }
                    // (the copy as chosen, its path as the system gave it, not its label)
                    let Some(path) = CHOSEN.with(|c| c.borrow().clone()).filter(|c| c.exists()) else {
                        p.set_note("Your game file is not there any more. Choose it again.".into());
                        p.set_picker_open(true);
                        return;
                    };
                    let Some(check) = check else {
                        finish(path);
                        return;
                    };
                    // (the builder's check of the copy on a thread of its own: it reads the package, and a dump's
                    // trees; the window stays live, Build waits for it)
                    p.set_checking(true);
                    let ticket = CHECK_TICKET.with(|t| t.get() + 1);
                    CHECK_TICKET.with(|t| t.set(ticket));
                    std::thread::spawn(move || {
                        let verdict = check(&path);
                        let _ = slint::invoke_from_event_loop(move || {
                            CHECKED.with(|c| {
                                if let Some(f) = c.borrow().as_ref() {
                                    f(path, verdict, ticket);
                                }
                            });
                        });
                    });
                });
                SETUP_CLOSED.with(|c| {
                    *c.borrow_mut() = Some(Box::new(move || {
                        if !a2.replace(true) {
                            let _ = t2.send(None);
                        }
                    }))
                });
                let _ = p.show();
            });
        });
        r.map_err(|e| NoWindow(e.to_string()))?;
        rx.recv().map_err(|_| NoWindow("the window thread stopped".into()))
    }

    /// The builder's version, as the windows' header shows it: kept until a window is needed (no window is made for
    /// it: a game already built starts with none).
    pub fn set_version(&self, version: &str) {
        let started = {
            let mut st = self.state.lock().unwrap_or_else(|e| e.into_inner());
            st.version = version.to_string();
            matches!(st.started, Some(Ok(())))
        };
        if started {
            let version = version.to_string();
            let _ = slint::invoke_from_event_loop(move || {
                with(|w| w.main.set_version(version.into()));
            });
        }
    }
}

/// A copy chosen in the setup: kept as the system gave it (CHOSEN) and shown as the chosen one, the list closed; one that
/// is not there, a folder with no romfs and exefs in it, or a path the profile can't name (not Unicode) said instead.
fn choose(p: &SetupWindow, path: PathBuf) {
    if path.as_os_str().is_empty() || !path.exists() {
        p.set_note("There is no such file or folder.".into());
        return;
    }
    if path.to_str().is_none() {
        p.set_note(
            "Longshot can't use that path: its name isn't Unicode. Rename the file or the folder it is in, then choose it."
                .into(),
        );
        return;
    }
    if path.is_dir() && !(path.join("romfs").is_dir() && path.join("exefs").is_dir()) {
        p.set_note(
            "That folder has no romfs and exefs folders in it. Choose your game folder, .nup or .nx file.".into(),
        );
        return;
    }
    p.set_note("".into());
    p.set_path_name(discover::name(&path).into());
    p.set_path(path.display().to_string().into());
    p.set_picker_open(false);
    // (the same copy again: a check of it under way still counts, and Build still waits for it)
    if CHOSEN.with(|c| c.borrow().as_ref() == Some(&path)) {
        return;
    }
    CHOSEN.with(|c| *c.borrow_mut() = Some(path));
    // (a check of the copy chosen before no longer counts; Build checks this one when pressed)
    CHECK_TICKET.with(|t| t.set(t.get() + 1));
    p.set_checking(false);
}

/// A licence's web page opened in the system's browser; nothing said when it can't be.
fn open_url(url: &str) {
    if url.starts_with("https://") {
        let _ = crash::desk::open(url);
    }
}

/// [`Pages`] on the builder's window; a window that can't open ends the flow (no button: Close).
pub struct UiPages<'a> {
    ui: &'a Ui,
    /// Why no window could open, when it could not.
    pub failed: Option<NoWindow>,
}

impl<'a> UiPages<'a> {
    /// Pages on `ui`.
    pub fn new(ui: &'a Ui) -> UiPages<'a> {
        UiPages { ui, failed: None }
    }
}

impl Pages for UiPages<'_> {
    fn page(&mut self, page: &Page) -> Option<usize> {
        if self.failed.is_some() {
            return None;
        }
        match self.ui.page(page) {
            Ok(hit) => hit,
            Err(e) => {
                self.failed = Some(e);
                None
            }
        }
    }
}

/// The UI thread: Slint's winit back end with its software renderer, the windows made (hidden), then its event loop
/// for as long as the builder runs (winit makes one event loop a process).
fn ui_thread(ready: mpsc::Sender<Result<(), NoWindow>>, cancel: Arc<Mutex<Cancel>>) {
    let made = (|| -> Result<Windows, NoWindow> {
        let no = |e: slint::PlatformError| NoWindow(e.to_string());
        slint::BackendSelector::new()
            .backend_name("winit".into())
            .renderer_name("software".into())
            .select()
            .map_err(no)?;
        let w = Windows {
            main: SetupWindow::new().map_err(no)?,
            progress: ProgressWindow::new().map_err(no)?,
            page: PageWindow::new().map_err(no)?,
        };
        let c = cancel.clone();
        w.main.on_cancel(move || {
            let f = c.lock().unwrap_or_else(|e| e.into_inner()).clone();
            f();
        });
        let c = cancel.clone();
        w.progress.on_cancel(move || {
            let f = c.lock().unwrap_or_else(|e| e.into_inner()).clone();
            f();
        });
        let c = cancel.clone();
        w.progress.window().on_close_requested(move || {
            let f = c.lock().unwrap_or_else(|e| e.into_inner()).clone();
            f();
            slint::CloseRequestResponse::HideWindow
        });
        // (closed: a build's Cancel while it shows one, else the setup's answer, none)
        let weak = w.main.as_weak();
        w.main.window().on_close_requested(move || {
            if weak.upgrade().is_some_and(|m| m.get_building()) {
                let f = cancel.lock().unwrap_or_else(|e| e.into_inner()).clone();
                f();
            } else if let Some(f) = SETUP_CLOSED.with(|c| c.borrow_mut().take()) {
                f();
            }
            slint::CloseRequestResponse::HideWindow
        });
        Ok(w)
    })();
    match made {
        Ok(w) => {
            WINDOWS.with(|cell| *cell.borrow_mut() = Some(w));
            let _ = ready.send(Ok(()));
            let _ = slint::run_event_loop_until_quit();
        }
        Err(e) => {
            let _ = ready.send(Err(e));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_facts_are_one_a_line_with_their_values_aligned() {
        let c = Confirm {
            title: "Longshot: trust a mod's code?",
            lines: &["Trust this mod's code?"],
            facts: &[("Mod", "ann.fast-travel"), ("Source", "https://mods.example/repo"), ("Code hash", "9f2c")],
            accept: "Trust",
            decline: "Don't trust",
        };
        assert_eq!(c.block(), "Mod        ann.fast-travel\nSource     https://mods.example/repo\nCode hash  9f2c");
        assert_eq!(Confirm { facts: &[], ..c }.block(), "");
    }
}
