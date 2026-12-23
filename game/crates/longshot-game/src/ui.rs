//! UI for the renderer (`game.h`'s `game_ui_present`, `game_ui_theme`, `game_ui_font`; game/DESIGN.md, "The
//! mods' UI in Rust"): the UI thread (`game_ui::thread::UiThread`) made at the first use,
//! the main thread's batches sent to it ([`Sink`], `api::services::ui::UiSink`), and each present's input handed
//! over and the newest frame given back as `gpu/vk/ui_draw.h`'s `MkwUiFrame`.
//!
//! The frame stays in the thread's handle (behind one `Mutex`, taken for a copy of the input and a pointer swap), and
//! its C view (whose arrays the view owns) beside the screens' state in [`Presents`]: both live until the next present,
//! whichever thread makes it (the renderer presents from several, one at a time).

use core::ffi::c_int;
use std::sync::{Arc, Mutex, OnceLock, PoisonError};

use api::services::ui::UiSink;
use game_ui::core::Msg;
use game_ui::draw::{FrameC, FrameView};
use game_ui::events::Event;
use game_ui::input::{Input, InputC, Output, OutputC, PauseNavigation};
use game_ui::style::SizeToken;
use game_ui::thread::UiThread;

use crate::screens::menu_frame::MenuFrame;
use crate::screens::startup::Startup;

fn thread() -> Option<&'static Mutex<UiThread>> {
    static T: OnceLock<Option<Mutex<UiThread>>> = OnceLock::new();
    // (at the game's own priority: what the player sees move (a scroll, a hover, a window opening) is this thread's
    //  frame, and below the game's busy threads its tick came a present late, the picture shown twice, then a jump.
    //  It sleeps while nothing changes)
    T.get_or_init(|| match UiThread::spawn(|| {}) {
        Ok(t) => {
            host_sys::log::info("mods: UI: its thread runs");
            Some(Mutex::new(t))
        }
        Err(e) => {
            host_sys::log::warn(&format!("mods: UI: its thread could not be made ({e}): no UI"));
            None
        }
    })
    .as_ref()
}

/// The main thread's way to UI: none while it is off.
#[must_use]
pub fn sink() -> Option<Arc<dyn UiSink>> {
    Some(Arc::new(Sink) as Arc<dyn UiSink>)
}

/// [`UiSink`] over the UI thread.
#[derive(Debug)]
pub struct Sink;

impl UiSink for Sink {
    fn send(&self, m: Msg) {
        if let Some(t) = thread() {
            t.lock().unwrap_or_else(PoisonError::into_inner).send(m);
        }
    }

    fn take_events(&self) -> (Vec<Event>, u64) {
        thread().map_or_else(|| (Vec::new(), 0), |t| t.lock().unwrap_or_else(PoisonError::into_inner).take_events())
    }
}

/// A frame's C view, kept with the presents.
struct View(FrameView);

// SAFETY: the view's raw pointers point into its own arrays and into the frame the UI thread's handle holds (a static
// behind a `Mutex`): neither belongs to the thread that made them, and both change only under [`Presents`]' lock.
unsafe impl Send for View {}

/// What the presents keep from one to the next, whichever thread makes each: the engine's screens and what the renderer
/// reads until the next present.
#[derive(Default)]
struct Presents {
    /// The frame's C view the renderer reads.
    view: Option<View>,
    /// What the UI asked, whose texts the output's C view points into.
    asked: Output,
    /// The start-up screen's state (the engine's screen, `crate::screens::startup`).
    startup: Startup,
    /// The Insert menu's frame's state.
    menu_frame: MenuFrame,
    /// Whether the last frame had the hosted page.
    hosted: bool,
    /// The player's asks for the compact menu or the full one, as last acted on (`Output::compacts`).
    compacts: u32,
    /// The C views of `asked`'s windows popped out, which the output points to.
    popouts: AskViews,
    /// The themes' generation the UI was last given (`api::themes::generation`).
    themes: u64,
    /// The menu's language the UI was last given: its text sizes and the texts' locale follow it.
    language: String,
    /// The player's asks for Modern dark back, as last acted on (`Output::theme_resets`).
    theme_resets: u32,
    /// The presents with the UI in use since its cost was last told, and those of them drawn without their own input's
    /// answer (a frame a tick behind: [`tell_cost`]).
    live: u32,
    late: u32,
}

/// Presents with the UI in use between two lines of its cost in the log.
const COST_EVERY: u32 = 600;

/// The UI's cost in the log, every [`COST_EVERY`] presents with the UI in use (`Handed::in_use`: the menu open, a window
/// focused, the pointer over one, the pause page's controls; a HUD's animation alone is not): its ticks' time then (median, p99, most), the share of those presents whose
/// frame did not answer their own input yet (shown a present late), and why: not waited for (the ticks too slow), or the
/// wait ran out.
fn tell_cost(p: &mut Presents, t: &mut UiThread, live: bool, late: bool) {
    if !live {
        return;
    }
    p.live += 1;
    p.late += u32::from(late);
    if p.live < COST_EVERY {
        return;
    }
    let (mut ticks, waits) = t.take_cost();
    ticks.sort_unstable();
    let at = |q: f64| {
        #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, clippy::cast_precision_loss)]
        let i = ((ticks.len().saturating_sub(1)) as f64 * q).round() as usize;
        ticks.get(i).map_or(0.0, |v| f64::from(*v) / 1000.0)
    };
    host_sys::log::info(&format!(
        "mods: UI: cost over {} presents in use: {} ticks, {:.2} ms median, {:.2} ms p99, {:.2} ms most; {:.1}% shown a \
         present late; waits: {} met, {} ran out, {} not waited for (ticks too slow)",
        p.live,
        ticks.len(),
        at(0.5),
        at(0.99),
        at(1.0),
        f64::from(p.late) * 100.0 / f64::from(p.live),
        waits.met,
        waits.ran_out,
        waits.slow
    ));
    p.live = 0;
    p.late = 0;
}

/// The C views of the windows popped out, kept with the presents.
#[derive(Default)]
struct AskViews(Vec<game_ui::input::PopoutAskC>);

// SAFETY: their titles point into `Presents::asked`, which changes only under [`Presents`]' lock, with them.
unsafe impl Send for AskViews {}

/// The one [`Presents`], locked for a whole present.
fn presents() -> &'static Mutex<Presents> {
    static P: OnceLock<Mutex<Presents>> = OnceLock::new();
    P.get_or_init(Mutex::default)
}

/// `n` items of `p`, or none for a null or empty one.
///
/// # Safety
///
/// `p` is null or points to `n` readable `T`s that live while the slice is used.
unsafe fn slice<'a, T>(p: *const T, n: u32) -> &'a [T] {
    if p.is_null() || n == 0 {
        return &[];
    }
    // SAFETY: the caller's: `p` points to `n` items.
    unsafe { std::slice::from_raw_parts(p, n as usize) }
}

/// The keys at a US keyboard's W, A, S, D, Q and R places on the Keyboard layout's keyboard: the hosted menu's moves
/// and tabs, as the game's (the input's `places`; the first four the output's `moves`, the held ones the renderer
/// repeats).
pub(crate) fn places() -> [u8; 6] {
    let keyboard = crate::binds::keyboard();
    b"WASDQR".map(|c| binds::key_on(keyboard, c))
}

/// `MkwUiPopoutIn` before `MKW_UI_VERSION` 18 (16 bytes: no `size`).
#[repr(C)]
#[derive(Clone, Copy)]
struct PopoutC16 {
    key: u64,
    scale: f32,
    close: u32,
}

/// The renderer's input as the UI reads it.
///
/// # Safety
///
/// `c`'s pointers are null or point to their counts' bytes or keys.
unsafe fn input_of(c: &InputC) -> Input {
    // SAFETY: the caller's.
    let (keys, text, compose) =
        unsafe { (slice(c.keys, c.nkeys), slice(c.text, c.ntext), slice(c.compose, c.ncompose)) };
    Input {
        flags: c.flags,
        pointer: c.pointer,
        buttons: c.buttons,
        pressed: c.pressed,
        released: c.released,
        nav: c.nav,
        wheel: c.wheel,
        dt: c.dt,
        now_ns: if c.version >= 9 { c.now_ns } else { 0 },
        glyphs: c.glyphs,
        // (the controls held are the game's to say: menu_input)
        pad: 0,
        pad_faces: None,
        pad_trail: game_ui::input::PadTrail::default(),
        pad_lost: false,
        gameplay_glyphs: None,
        // (the game's icons are the game's to say: menu_input)
        prompt_icons: None,
        keys: keys.to_vec(),
        places: places().map(u16::from),
        repeat_keys: if c.version >= 14 {
            // SAFETY: the caller's: `nrepeat_keys` readable key codes.
            unsafe { slice(c.repeat_keys, c.nrepeat_keys) }.to_vec()
        } else {
            Vec::new()
        },
        text: String::from_utf8_lossy(text).into_owned(),
        compose: String::from_utf8_lossy(compose).into_owned(),
        compose_caret: usize::try_from(c.compose_caret).ok(),
        // (the page hosted is the menu's to say: menu_input)
        host: None,
        pause_overlay: Default::default(),
        taken: (c.flags & game_ui::input::flag::TAKEN != 0).then_some(c.taken),
        // (version 12: the windows the host shows popped out, the one the pointer is in, the one with the focus)
        //  (version 18: each with the size the player gave its system window and its number; 16 bytes each before it)
        popouts: if c.version >= 18 {
            // SAFETY: the caller's: `npopouts` of them.
            unsafe { slice(c.popouts, c.npopouts) }
                .iter()
                .map(|p| game_ui::input::Popout {
                    key: p.key,
                    scale: p.scale,
                    close: p.close != 0,
                    size: (p.size.iter().all(|v| v.is_finite() && *v > 0.0)).then_some(p.size),
                    size_gen: p.size_gen,
                })
                .collect()
        } else if c.version >= 12 {
            // SAFETY: the caller's: `npopouts` of them, in the layout of their version.
            unsafe { slice(c.popouts.cast::<PopoutC16>(), c.npopouts) }
                .iter()
                .map(|p| game_ui::input::Popout {
                    key: p.key,
                    scale: p.scale,
                    close: p.close != 0,
                    size: None,
                    size_gen: 0,
                })
                .collect()
        } else {
            Vec::new()
        },
        pointer_in: if c.version >= 12 { c.pointer_in } else { 0 },
        focus_in: if c.version >= 12 { c.focus_in } else { 0 },
        parked: Vec::new(),
        early: game_ui::input::Typed::default(),
        // (version 14: where the wheel turned, and the present's number the output answers with)
        wheel_at: (c.version >= 16 && c.flags & game_ui::input::flag::WHEEL_AT != 0).then_some(c.wheel_at),
        serial: if c.version >= 16 { c.serial } else { 0 },
    }
}

/// One present: its input handed to the UI thread and the newest frame given back (the renderer's until its next
/// call), and what the UI asks of the renderer in `out`. Null while UI is off or before its first frame.
///
/// # Safety
///
/// `input` is null or a valid `MkwUiInput` (its arrays as its counts say), `out` null or writable. The caller makes
/// its presents one at a time, from any thread, and reads a frame and `out`'s texts only until its next call (the
/// renderer: `present_image`'s lock).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_ui_present(
    input: *const InputC,
    width: u32,
    height: u32,
    out: *mut OutputC,
) -> *const FrameC {
    let Some(t) = thread() else { return std::ptr::null() };
    // SAFETY: the caller's: null or a valid input.
    let inp = unsafe { input.as_ref() }.map_or_else(Input::default, |c| {
        // SAFETY: the caller's: its arrays as its counts say.
        unsafe { input_of(c) }
    });
    // (the start-up screen, as the renderer has it now: the engine's own tree, sent before this present's input)
    let startup = host_sys::settings_link::startup_view();
    let mut p = presents().lock().unwrap_or_else(PoisonError::into_inner);
    let p = &mut *p;
    let mut g = t.lock().unwrap_or_else(PoisonError::into_inner);
    // (the engine's screens' messages of this present, handed over with its input at once (UiThread::hand): the
    //  thread never applies the menu's frame's Gone with an older input that still hosts its page)
    let mut msgs = Vec::new();
    // (the themes, when the list is another than the UI's: the mods' at the start, then each change)
    let themes = api::themes::generation();
    if themes != p.themes {
        p.themes = themes;
        msgs.push(Msg::Themes(api::themes::list()));
    }
    p.startup.tick(startup.as_ref(), &mut |m| msgs.push(m));
    if let Some(v) = startup.as_ref() {
        let code = host_sys::settings_link::c_text(&v.menu_lang[..]);
        if !code.is_empty() && code != p.language {
            p.language.clone_from(&code);
            msgs.push(Msg::Language(code));
        }
    }
    // (where the menu's page goes: in the frame's card, its tabs and its power menu in the banner, the page's room
    //  ending at the hint bar's top; compact, when the player's is)
    let mut inp = inp;
    // (the menu's: its page hosted, its moves, its unit; the renderer knows none of it)
    let (unit, safe, share) =
        if input.is_null() { (0.0, 0.0, 1.0) } else { crate::menu_input::input(&mut inp, width, height) };
    let settings = host_sys::settings_link::now();
    let compact = settings.is_some_and(|s| s.compact_menu != 0);
    // (the Insert menu's frame while the menu hosts its page: its help from the last tick's asks)
    let open = inp.host.as_ref().is_some_and(|h| h.surface == 1 && unit > 0.0);
    let pointer = p.asked.flags & game_ui::input::out::POINTER != 0;
    let (hosted, keys) = p.menu_frame.settle(open, p.hosted, pointer, p.asked.focused);
    let menu = open.then(|| {
        let owned = |x: &Option<Arc<str>>| x.as_deref().unwrap_or("").to_owned();
        let (label, help) = (owned(&p.asked.label), owned(&p.asked.help));
        let typing = p.asked.flags & game_ui::input::out::TEXT != 0;
        let text = |b: Option<&[u8]>| b.map(host_sys::settings_link::c_text).unwrap_or_default();
        #[allow(clippy::cast_precision_loss, reason = "a window's size")]
        crate::screens::menu_frame::FrameIn {
            w: width as f32,
            h: height as f32,
            unit,
            safe,
            hosted,
            label,
            help,
            typing,
            version: text(startup.as_ref().map(|v| &v.version[..])),
            run_name: text(startup.as_ref().map(|v| &v.run_name[..])),
            lang: text(startup.as_ref().map(|v| &v.menu_lang[..])),
            keys,
            compact,
            theme: settings.map_or(0, |s| s.menu_theme),
            card_radius: Some(
                api::themes::get(settings.map_or(0, |s| i64::from(s.menu_theme))).size(SizeToken::RadiusCard),
            ),
            // (the key bound as the Controls grid names it; a code with no name of its own as its name; none: 0)
            compact_key: settings
                .as_ref()
                .and_then(|s| u16::try_from(s.compact_menu_key).ok())
                .filter(|vk| *vk != 0)
                .and_then(|vk| key_names::shown(vk).or_else(|| key_names::name(vk))),
            pad: p.asked.flags & game_ui::input::out::PAD != 0,
            dropdown: p.asked.flags & game_ui::input::out::DROPDOWN != 0,
            hints: p
                .asked
                .hints
                .as_deref()
                .unwrap_or_default()
                .iter()
                .map(|h| {
                    (h.action.name().to_owned(), h.label.to_string(), h.key_name.as_deref().unwrap_or("").to_owned())
                })
                .collect(),
        }
    });
    // Place the page and its interactive header slots from this present's frame.
    if let (Some(h), Some(frame)) = (&mut inp.host, &menu) {
        frame.screen().place_page(h, share);
    }
    p.menu_frame.tick(menu, &mut |x| msgs.push(x));
    let pause_display = inp.host.as_ref().map_or(0, |h| h.pause_display);
    let pause_visit = inp.host.as_ref().and_then(|host| host.pause_input_page);
    let in_serial = inp.serial;
    // (handed over, the wait for its tick made without the thread's lock: a mod's batch sent meanwhile is not held up)
    let mut handed = g.hand(msgs, inp, width, height);
    drop(g);
    handed.wait();
    let mut g = t.lock().unwrap_or_else(PoisonError::into_inner);
    let in_use = handed.in_use; // (the presents its tick times and waits are of: one count, game_ui::thread::in_use)
    let (frame, mut o) = g.take(handed);
    o.retain_pause_hits(pause_display, pause_visit);
    if o.pause_cancelled.is_some_and(|visit| Some(visit) == pause_visit) {
        host_sys::movie::pause_cancel();
    }
    game_core::menus::pause_pages::set_covered_actions(&o.pause_covered_actions);
    if let Some((display, [gaps, rows])) = o.pause_footer_extent
        && display == pause_display
    {
        game_core::menus::pause_pages::set_footer_extent(display, gaps, rows);
    }
    for &(visit, input_key) in &o.pause_actions {
        if Some(visit) == pause_visit {
            game_core::menus::pause_pages::activate_footer_action(visit, input_key);
        }
    }
    if let Some((visit, request)) = o.pause_navigation
        && Some(visit) == pause_visit
    {
        match request {
            PauseNavigation::ControllerBack => game_core::menus::pause_pages::controller_back(visit),
            PauseNavigation::Back => game_core::menus::pause_pages::pointer_back(visit),
            PauseNavigation::Turn(right) => game_core::menus::pause_pages::wheel_turn(visit, right),
        }
    }
    let hosted = frame.is_some_and(|f| f.roots.iter().any(|r| r.kind == game_ui::draw::root::HOSTED));
    p.hosted = hosted;
    crate::menu_input::presented(hosted, &o);
    // (the pointer, wheel and click over the pause map that no mod's control took: the built-in map cursor's, once
    //  each: game_ui::map::CursorFeed)
    if let Some(m) = o.map_cursor {
        game_core::map::cursor_input(m.mouse, m.wheel, m.click);
    }
    let view = frame.map(|f| View(f.view_for_pause(pause_display)));
    tell_cost(p, &mut g, in_use, in_serial > 0 && o.seen < in_serial);
    drop(g);
    // (the compact key or button: the Compact menu row flipped, once for each ask)
    if o.compacts.wrapping_sub(p.compacts) % 2 == 1 {
        crate::menu::set("compact_menu", i32::from(!compact));
    }
    p.compacts = o.compacts;
    // (the way back from a mod's theme that cannot be read: the Menu theme at Modern dark)
    if o.theme_resets != p.theme_resets {
        crate::menu::set("menu_theme", 0);
        host_sys::log::info("game: the Menu theme set back to Modern dark by the player's key");
    }
    p.theme_resets = o.theme_resets;
    p.asked = o;
    let mut c = p.asked.c();
    // (the windows popped out: their C views kept with the output, their titles pointing into it)
    p.popouts = AskViews(p.asked.popouts.iter().map(game_ui::input::PopoutAsk::c).collect());
    c.popouts = if p.popouts.0.is_empty() { std::ptr::null() } else { p.popouts.0.as_ptr() };
    c.npopouts = u32::try_from(p.popouts.0.len()).unwrap_or(0);
    let [w, a, s, d, ..] = places();
    c.moves = [w, a, s, d];
    if !out.is_null() {
        // SAFETY: the caller's: writable. Its texts point into `asked`, kept until the next call.
        unsafe { out.write(c) };
    }
    p.view = view;
    // (the view's address: in the static, so it stays when the lock is let go, until the next present)
    p.view.as_ref().map_or(std::ptr::null(), |v| v.0.as_ptr())
}

/// The Menu theme the tokens resolve against: its place in the themes' list (0 Modern dark, 1 Classic, 2 Modern blue,
/// then the mods'). Any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_ui_theme(theme: c_int) {
    if let Some(t) = thread() {
        t.lock().unwrap_or_else(PoisonError::into_inner).send(Msg::Theme(theme));
    }
}

/// A font the renderer has (the game's menu font), for the UI's fallbacks and the style's font "game"; the bytes
/// copied. Any thread.
///
/// # Safety
///
/// `data` is null or points to `len` readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_ui_font(data: *const u8, len: usize) {
    if data.is_null() || len == 0 || len > 64 << 20 {
        return;
    }
    let Some(t) = thread() else { return };
    // SAFETY: the caller's: `len` readable bytes.
    let bytes = unsafe { std::slice::from_raw_parts(data, len) }.to_vec();
    // (the main thread's measure in the same fonts: a text in the style's font "game" measures as it is drawn)
    game_ui::text::host_font(&bytes);
    t.lock().unwrap_or_else(PoisonError::into_inner).send(Msg::Font(bytes));
}

#[cfg(test)]
mod handover_tests {
    use super::*;
    use host_sys::settings_link::{LsStartupView, fake_startup};

    /// Presents from a thread of its own until a frame comes that `done` takes; false when none does.
    fn presents_until(done: fn(&FrameC) -> bool) -> bool {
        std::thread::spawn(move || {
            (0..400).any(|_| {
                // SAFETY: no input and no output: both may be null.
                let p = unsafe { game_ui_present(std::ptr::null(), 1280, 720, std::ptr::null_mut()) };
                // SAFETY: the frame lives until the next present, and the presents here are one at a time.
                let got = unsafe { p.as_ref() }.is_some_and(done);
                if !got {
                    std::thread::sleep(std::time::Duration::from_millis(5));
                }
                got
            })
        })
        .join()
        .unwrap()
    }

    #[test]
    fn the_output_names_the_keys_that_move_on_the_keyboard_layout_s_keyboard() {
        // (the renderer repeats these held: AZERTY's Z and Q, not its A, a tab key there)
        let _one = crate::settings_now::FAKE_LINK.lock().unwrap_or_else(PoisonError::into_inner);
        let moves = |keyboard| {
            crate::binds::set_keyboard(keyboard);
            let mut out = OutputC::default();
            // SAFETY: no input; `out` writable.
            unsafe { game_ui_present(std::ptr::null(), 1280, 720, &raw mut out) };
            out.moves
        };
        assert_eq!(moves(1), *b"ZQSD", "AZERTY");
        assert_eq!(moves(3), [0xBC, b'A', b'O', b'E'], "Dvorak: , A O E");
        assert_eq!(moves(0), *b"WASD");
    }

    #[test]
    fn the_game_s_thread_takes_the_presents_over_from_the_start_up_screen_s() {
        // (the renderer presents the start-up screen from a paint thread of its own, then the game's frames from other
        // threads, one present at a time: vk_main.cpp prepare_with_screen, vk_replay.cpp present_image's lock)
        fake_startup(Some(LsStartupView { on: 1, fraction: 0.5, ..LsStartupView::default() }));
        assert!(presents_until(|f| f.nbatches > 0), "the start-up screen is drawn");
        fake_startup(None);
        assert!(
            presents_until(|f| f.nbatches == 0),
            "the next thread gets frames, and the start-up screen is gone from them"
        );
    }
}

#[cfg(test)]
mod menu_line_tests {
    use super::*;
    use crate::screens::menu_frame::FrameIn;
    use api::services::menu_input::{Hosted, MENU_MOD, Present};
    use game_ui::core::Core;
    use game_ui::shadow::{Grants, Shadow};

    /// The menu's frame's line while it hosts no page.
    const LINE: &str = "The menu is starting.";

    /// The renderer's input as the UI reads it: the Insert menu open, hosting `system/menu`'s page.
    fn menu_open() -> Input {
        // SAFETY: every field of `InputC` is a number or a pointer, and all-zero (null) is one of each.
        let c: InputC = unsafe { std::mem::zeroed() };
        // SAFETY: its pointers are null, their counts 0.
        let mut input = unsafe { input_of(&c) };
        let open = Present {
            host: Some(Hosted { mod_id: MENU_MOD.to_owned(), surface: 1 }),
            menu_open: true,
            hosting: true,
            ..Present::default()
        };
        crate::menu_input::apply(&mut input, &open, 1920, 1080, 2);
        if let Some(h) = input.host.as_mut() {
            h.rect = [300.0, 80.0, 1100.0, 1000.0];
        }
        input
    }

    /// The UI with the menu's frame as the first present after Insert sends it (the present before had no hosted
    /// page), and `system/menu`'s page when `page`.
    fn ui(page: bool) -> Core {
        let mut core = Core::new();
        if page {
            let b = serde_json::json!([["create", 1, "Box", null], ["mount", 1, "settings", null]]);
            let settings = Grants { settings: true, ..Grants::default() };
            let changes = Shadow::default().commit(&b, settings, &|_| Ok(())).unwrap();
            core.apply(Msg::Batch { mod_serial: 7, id: Arc::from("system/menu"), name: Arc::from("Menu"), changes });
        }
        let f = FrameIn {
            w: 1920.0,
            h: 1080.0,
            unit: 1.35,
            safe: 27.0,
            hosted: false,
            lang: "en".into(),
            ..FrameIn::default()
        };
        MenuFrame::default().tick(Some(f), &mut |m| core.apply(m));
        let _ = core.tick(&menu_open(), 1920, 1080);
        core
    }

    #[test]
    fn the_menus_starting_line_never_shows_in_a_tick_that_hosts_a_page() {
        let core = ui(true);
        assert!(core.hosted().is_some(), "system/menu's page is hosted");
        let line = core.find(LINE).expect("the frame has its line");
        assert_eq!(core.layout_of(line.0, line.1), None, "\"{LINE}\" is drawn over the page hosted in the same tick");
    }

    #[test]
    fn the_menus_starting_line_shows_while_no_page_is_hosted() {
        let core = ui(false);
        assert!(core.hosted().is_none(), "no page");
        let line = core.find(LINE).expect("the frame has its line");
        assert!(core.layout_of(line.0, line.1).is_some(), "\"{LINE}\" is drawn while the menu hosts no page");
    }
}
