//! The fake game's UI (`game.ui`): the UI thread's [`Core`], run synchronously at each frame of the test, so a mod's
//! `longshot/ui` tree gets real layout (taffy, parley with the bundled fonts) headless, and the reference
//! renderer draws its picture (`snapshot()`). The test acts as the player through the same input the renderer gives.

use std::cell::RefCell;
use std::sync::Arc;

use api::services::ui::UiSink;
use game_core::menus::pause_pages;
use game_ui::core::{Core, Host, Msg};
use game_ui::draw::Frame;
use game_ui::events::{Event, Kind as Ev, Payload};
use game_ui::input::{Input, button, flag, nav, out};
use game_ui::menu_layout::Screen;
use game_ui::reference::Textures;
use serde_json::{Value as J, json};

/// The target the fake game draws at.
pub const SIZE: [u32; 2] = [1920, 1080];

// (the UI's Core holds the fonts' caches, which stay on one thread: the fake game's, where the test, the services and
//  its sink all run)
thread_local! {
    static INNER: RefCell<Inner> = RefCell::new(Inner::default());
    // Simulate a present finishing just after the script thread drained its events.
    #[cfg(test)]
    pub(super) static DELAY_NEXT_PRESS: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
}

struct Inner {
    core: Core,
    /// The target, pixels ([`SIZE`], or what a test hosts a page at).
    size: [u32; 2],
    events: Vec<Event>,
    textures: Textures,
    /// The last frame drawn, made a picture only when a test asks for one (`snapshot`): its textures are `textures` as
    /// they were taken for it, as no later frame came. Most frames are never looked at, and a 1080p picture of each
    /// was most of the menu's tests' time.
    frame: Option<Frame>,
    /// The page the test hosts as the Insert menu hosts one (`game.ui.host`): its input is the menu's.
    host: Option<Host>,
    /// The Compact menu setting, which the compact key or button flips, and its asks acted on.
    compact: bool,
    compacts: u32,
    /// The Menu themes there are (the built-in three, then the tested mod's), and its asks for Modern dark back.
    themes: i32,
    theme_resets: u32,
    /// Each mod's batches kept (by its id): how many, and the last one's changes as `Change::summary` gives them.
    batches: std::collections::HashMap<String, (u64, J)>,
    /// Each World root's place as the main thread last told it (none: not shown), by its mod's serial and its id.
    worlds: std::collections::HashMap<(u32, u32), Option<game_ui::core::WorldPlace>>,
    /// The maps and their roots' and anchors' places as the main thread last told them (`game.ui.maps`).
    map: Arc<game_ui::map::MapFrame>,
    /// Where the test last put the pointer on the picture (a hover, a press, a drag, the wheel; none: off it, or never
    /// put): where `game.ui.wheel(null)` turns the wheel. A frame's own present moves no pointer.
    pointer: Option<[f32; 2]>,
    /// The wheel turned since the last frame (`game.ui.wheel`): where, and its lines (up positive), given the UI with
    /// the next frame's present and its dt, as the renderer gives it the wheel turned since its last present.
    wheel: Option<([f32; 2], f32)>,
    /// Where the left button is held (`game.ui.down`, until `game.ui.up`): each frame's present holds it there.
    held: Option<[f32; 2]>,
}

impl Default for Inner {
    fn default() -> Self {
        Self {
            core: Core::default(),
            size: SIZE,
            events: Vec::new(),
            textures: Textures::default(),
            frame: None,
            host: None,
            compact: false,
            compacts: 0,
            themes: 3,
            theme_resets: 0,
            batches: std::collections::HashMap::new(),
            worlds: std::collections::HashMap::new(),
            map: Arc::default(),
            pointer: None,
            wheel: None,
            held: None,
        }
    }
}

/// The Insert menu's parts on a target of `size`, at the Medium Menu size (`game_ui::menu_layout`).
fn menu_screen(size: [u32; 2], compact: bool) -> Screen {
    #[allow(clippy::cast_precision_loss)]
    let (w, h) = (size[0] as f32, size[1] as f32);
    Screen { w, h, unit: h / 720.0 * 0.9, safe: h * 0.025, compact, bar: false }
}

/// A settings page's host as the menu hosts one: in its card, its tabs and its power menu in the banner.
fn menu_host(mod_id: &str, size: [u32; 2], compact: bool) -> Host {
    let m = menu_screen(size, compact);
    let mut host = Host { mod_id: mod_id.into(), surface: 1, ..Host::default() };
    m.place_page(&mut host, 1.0);
    host
}

/// A debug page's place on a 1920 x 1080 target.
const DEBUG_RECT: [f32; 4] = [240.0, 160.0, 1680.0, 980.0];

/// UI as the fake game runs it (its state the fake game's thread's).
#[derive(Debug, Default)]
pub struct FakeUi;

fn with<T>(f: impl FnOnce(&mut Inner) -> T) -> T {
    INNER.with(|i| f(&mut i.borrow_mut()))
}

impl UiSink for FakeUi {
    fn send(&self, m: Msg) {
        with(|g| {
            // (the test's runs never read the system's fonts: the same pictures on every PC)
            g.core.fonts().set_system_auto(false);
            if let Msg::Batch { id, changes, .. } = &m {
                let e = g.batches.entry(id.to_string()).or_insert((0, J::Null));
                e.0 += 1;
                e.1 = changes.iter().map(game_ui::ops::Change::summary).collect();
            }
            if let Msg::World { mod_serial, id, place } = &m {
                g.worlds.insert((*mod_serial, *id), *place);
            }
            if let Msg::Map(f) = &m {
                g.map = Arc::clone(f);
            }
            g.core.apply(m);
        });
    }

    fn take_events(&self) -> (Vec<Event>, u64) {
        with(|g| {
            #[cfg(test)]
            if g.events.iter().any(|e| e.kind == Ev::Press) && DELAY_NEXT_PRESS.replace(false) {
                return (Vec::new(), 0);
            }
            (std::mem::take(&mut g.events), 0)
        })
    }
}

fn draw(g: &mut Inner, f: Frame) {
    g.textures.take(&f);
    g.frame = Some(f);
}

impl FakeUi {
    pub(super) fn click_pause_footer(&self, visit: u64, key: u64) {
        // A test can chain openPause().pressFooter() before the first frame hosts the page.
        self.tick(&Input::default());
        with(|g| g.core.click_pause_footer(visit, key));
        self.tick(&Input::default());
    }

    pub(super) fn tick(&self, input: &Input) {
        with(|g| {
            let mut input = input.clone();
            // (the inputs held: the test's controller (setPad) as the controller's own buttons, by the bindings, and where
            // the game's faces are, as the game fills them)
            input.pad |= host_sys::devices::pad_raw() & binds::chord::INPUTS;
            input.pad_faces = Some(host_sys::bindings::faces());
            let page =
                (g.host.is_none() && pause_pages::active_page().is_some()).then(pause_pages::hosted_page).flatten();
            let visit = page.as_ref().filter(|p| p.interactive).map(|p| p.visit);
            let presses = pause_pages::OverlayState::Visible.page_press(visit);
            if let Some(h) = &g.host {
                input.flags |= flag::MENU_OPEN | flag::HOSTED;
                input.host = Some(h.clone());
            } else if let Some(page) = page {
                // The fake has no native panes. Give the active body a fixed viewport at 1920 x 1080.
                input.flags |= flag::HOSTED;
                let mut pause_nav = 0;
                if presses.buttons & (1 << host_sys::input::HID_BITS[0]) != 0 {
                    pause_nav |= nav::CONFIRM;
                }
                if presses.reorder {
                    pause_nav |= nav::REORDER;
                }
                input.host = Some(Host {
                    rect: [0.0, 108.0, 1920.0, 1012.5],
                    pause_nav: (pause_nav != 0).then_some(input.nav | pause_nav),
                    pause_confirm: presses.confirm,
                    pause_shortcuts: presses.shortcuts,
                    ..Host::pause(page.owner, &page.id, page.interactive.then_some(page.visit))
                });
            }
            if input.flags & flag::POINTER_IN != 0 {
                g.pointer = Some(input.pointer);
            }
            if let Some(f) = g.core.tick(&input, g.size[0], g.size[1]) {
                draw(g, f);
            }
            // (compact: the setting flipped, the menu's page laid out so from the next present, as the game's)
            // (what the UI asks of its host after the present: its Back and close asks are given once)
            let output = g.core.output();
            pause_pages::set_covered_actions(&output.pause_covered_actions);
            for &(visit, key) in &output.pause_actions {
                pause_pages::activate_footer_action(visit, key);
            }
            let asks = output.compacts;
            // (the pause map's pointer, wheel and click no mod's control took: the built-in cursor's, as the game feeds it)
            if let Some(m) = output.map_cursor {
                game_core::map::cursor_input(m.mouse, m.wheel, m.click);
            }
            if asks.wrapping_sub(g.compacts) % 2 == 1 {
                g.compact = !g.compact;
            }
            g.compacts = asks;
            // (the way back from a mod's theme: Modern dark, as the game sets the Menu theme)
            let resets = output.theme_resets;
            if resets != g.theme_resets {
                g.theme_resets = resets;
                g.core.apply(Msg::Theme(0));
            }
            let compact = g.compact;
            if let Some(h) = g.host.as_mut().filter(|h| h.surface == 1) {
                *h = menu_host(&h.mod_id, g.size, compact);
            }
            // (a debug page: Back, or its close box, closes it from the next present, as the game's menu does on that
            //  ask; its Window hears onClose then)
            if output.flags & (out::BACK | out::CLOSE) != 0 && g.host.as_ref().is_some_and(|h| h.surface == 2) {
                g.host = None;
                g.size = SIZE;
            }
            let ev = g.core.take_events();
            g.events.extend(ev);
            // (a focused window takes the player's input from the game, as in the game; passInput leaves it)
            host_sys::fake::set_ui_focus(output.flags & game_ui::input::out::FOCUS != 0);
            host_sys::fake::set_popout_focus(output.flags & game_ui::input::out::LEAVES_PAD != 0);
        });
    }

    /// One call of `game.ui`'s.
    pub fn call(&self, op: &str, a: &J) -> Result<J, String> {
        match op {
            // (each frame of the test: a present with no input, its dt the frame's: the animations' clock)
            "tick" => {
                #[allow(clippy::cast_possible_truncation)]
                let dt = a.as_f64().map_or(1.0 / 60.0, |d| d as f32);
                // (the present on the host's clock, the fake's: the frame's, as longshot/time's now() reads it; with the
                //  wheel turned since the last one, at the place it turned)
                let (wheel_at, lines) = with(|g| g.wheel.take()).map_or((None, 0.0), |(at, l)| (Some(at), l));
                let held = with(|g| g.held);
                self.tick(&Input {
                    dt,
                    now_ns: host_sys::time::now_ns(),
                    wheel: [0.0, lines],
                    wheel_at,
                    pointer: held.unwrap_or_default(),
                    buttons: if held.is_some() { button::LEFT } else { 0 },
                    flags: if held.is_some() { flag::POINTER_IN } else { 0 },
                    ..Input::default()
                });
                Ok(J::Null)
            }
            "tree" => Ok(with(|g| g.core.tree())),
            // (a mod's settings or debug page hosted, as the Insert menu hosts one; null: none)
            "host" => {
                let host = match a {
                    J::Null => None,
                    J::Object(o) => {
                        let mod_id = o.get("mod").and_then(J::as_str).ok_or("game.ui.host({ mod, surface? })")?;
                        let surface = match o.get("surface").and_then(J::as_str) {
                            None | Some("settings") => 1,
                            Some("debug") => 2,
                            Some(_) => return Err("game.ui.host: surface is \"settings\" or \"debug\"".into()),
                        };
                        // (the window the test hosts it in: the target's size from now on)
                        let side = |k: &str, d: u32| -> Result<u32, String> {
                            match o.get(k) {
                                None | Some(J::Null) => Ok(d),
                                Some(v) => v
                                    .as_u64()
                                    .and_then(|v| u32::try_from(v).ok())
                                    .filter(|v| (320..=8192).contains(v))
                                    .ok_or_else(|| format!("game.ui.host: {k} is pixels, 320 to 8192")),
                            }
                        };
                        let size = [side("width", SIZE[0])?, side("height", SIZE[1])?];
                        let compact = with(|g| {
                            g.size = size;
                            g.compact
                        });
                        Some(if surface == 1 {
                            menu_host(mod_id, size, compact)
                        } else {
                            Host { rect: DEBUG_RECT, mod_id: mod_id.into(), surface, ..Host::default() }
                        })
                    }
                    _ => return Err("game.ui.host({ mod, surface? }) or host(null)".into()),
                };
                with(|g| {
                    if host.is_none() {
                        g.size = SIZE;
                    }
                    g.host = host;
                });
                self.tick(&Input::default());
                Ok(J::Null)
            }
            "layout" | "press" | "click" => {
                let key = self.target(a)?;
                if op == "layout" {
                    let r = with(|g| g.core.layout_of(key.0, key.1))
                        .ok_or("game.ui.layout: it is not laid out (not shown?)")?;
                    return Ok(json!({ "x": r[0], "y": r[1], "width": r[2], "height": r[3] }));
                }
                let p = with(|g| g.core.middle_of(key)).ok_or("game.ui.press: it is not drawn")?;
                let at = |pressed, released, buttons| Input {
                    flags: flag::POINTER_IN,
                    pointer: p,
                    pressed,
                    released,
                    buttons,
                    ..Input::default()
                };
                self.tick(&at(0, 0, 0));
                self.tick(&at(button::LEFT, 0, button::LEFT));
                self.tick(&at(0, button::LEFT, 0));
                Ok(J::Null)
            }
            // (the left button pressed over a node and held there, the frames presenting it held, until `up`: a click
            //  the mod draws between)
            "down" => {
                let key = self.target(a)?;
                let p = with(|g| g.core.middle_of(key)).ok_or("game.ui.down: it is not drawn")?;
                let at = |pressed, buttons| Input {
                    flags: flag::POINTER_IN,
                    pointer: p,
                    pressed,
                    buttons,
                    ..Input::default()
                };
                self.tick(&at(0, 0));
                self.tick(&at(button::LEFT, button::LEFT));
                with(|g| g.held = Some(p));
                Ok(J::Null)
            }
            "up" => {
                let p = with(|g| g.held.take()).ok_or("game.ui.up: no button held (game.ui.down first)")?;
                self.tick(&Input { flags: flag::POINTER_IN, pointer: p, released: button::LEFT, ..Input::default() });
                Ok(J::Null)
            }
            "nav" => {
                let bit = match a.as_str() {
                    Some("up") => nav::UP,
                    Some("down") => nav::DOWN,
                    Some("left") => nav::LEFT,
                    Some("right") => nav::RIGHT,
                    Some("confirm") => nav::CONFIRM,
                    Some("back") => nav::BACK,
                    Some("tabPrev") => nav::TAB_PREV,
                    Some("tabNext") => nav::TAB_NEXT,
                    Some("reset") => nav::RESET,
                    Some("compact") => nav::COMPACT,
                    _ => {
                        return Err("game.ui.nav(dir): \"up\", \"down\", \"left\", \"right\", \"confirm\", \"back\", \
                                     \"tabPrev\", \"tabNext\", \"reset\" or \"compact\""
                            .into());
                    }
                };
                self.tick(&Input { nav: bit, flags: flag::PAD, ..Input::default() });
                Ok(J::Null)
            }
            "type" => {
                let text = a.as_str().ok_or("game.ui.type(text): text")?;
                self.tick(&Input { text: text.into(), ..Input::default() });
                Ok(J::Null)
            }
            "key" => {
                // (a code, or { vk, ctrl } with Ctrl held)
                let (vk, flags) = match a {
                    J::Object(o) => (o.get("vk"), if o.get("ctrl") == Some(&J::Bool(true)) { flag::CTRL } else { 0 }),
                    v => (Some(v), 0),
                };
                let vk = vk
                    .and_then(J::as_u64)
                    .and_then(|v| u16::try_from(v).ok())
                    .ok_or("game.ui.key(vk): a virtual-key code")?;
                self.tick(&Input { keys: vec![vk], flags, ..Input::default() });
                Ok(J::Null)
            }
            // (the player presses on one node, drags to another's middle and lets go: { target, onto })
            // (the player moves the item a node is in to another place of its list, drawn or not: { target, to })
            "reorder" => {
                let key = self.direct_target(&a["target"])?;
                let to = a["to"].as_u64().and_then(|v| usize::try_from(v).ok());
                let to = to.ok_or("game.ui.reorder(target, to): a place, from 0")?;
                if !with(|g| g.core.reorder_now(key, to)) {
                    return Err("game.ui.reorder: not in a list that can be put in order, or no such place".into());
                }
                self.tick(&Input::default());
                Ok(J::Null)
            }
            "drag" => {
                let at = |t: &J| {
                    let key = self.target(t)?;
                    with(|g| g.core.middle_of(key)).ok_or_else(|| "game.ui.drag: it is not drawn".to_string())
                };
                self.drag(at(&a["target"])?, at(&a["onto"])?);
                Ok(J::Null)
            }
            // (a control given a value by the player at once: { target, value })
            "change" => {
                let key = self.direct_target(&a["target"])?;
                let payload = match &a["value"] {
                    J::String(t) => Payload::Text(t.clone()),
                    v => Payload::Number(v.as_f64().ok_or("game.ui.change(target, value): a number or a text")?),
                };
                if !with(|g| g.core.change(key, payload)) {
                    return Err("game.ui.change: not a control that hears a change (or it is disabled)".into());
                }
                self.tick(&Input::default());
                Ok(J::Null)
            }
            // (a control acted on by the player at once: pressed, its text submitted (a change first), its default
            //  asked for)
            "activate" | "submit" | "reset" => {
                let key = self.direct_target(&a["target"])?;
                let ok = with(|g| match op {
                    "activate" => g.core.act(key, Ev::Press, Payload::None),
                    "reset" => g.core.act(key, Ev::Reset, Payload::None),
                    _ => {
                        let text = a["text"].as_str().unwrap_or_default().to_string();
                        g.core.change(key, Payload::Text(text.clone()));
                        g.core.act(key, Ev::Submit, Payload::Text(text))
                    }
                });
                if !ok {
                    return Err(format!("game.ui.{op}: not a control that hears it (or it is disabled)"));
                }
                self.tick(&Input::default());
                Ok(J::Null)
            }
            // (how a node is drawn, and a colour as the theme draws it: what a test compares a look with)
            "look" => {
                let key = self.target(a)?;
                with(|g| g.core.look_of(key.0, key.1))
                    .ok_or_else(|| "game.ui.look: it is not laid out (not shown?)".into())
            }
            "color" => {
                let text = a.as_str().ok_or("game.ui.color(text): \"#rrggbb\", \"#rrggbbaa\" or \"$token\"")?;
                let c =
                    with(|g| g.core.color(text)).ok_or_else(|| format!("game.ui.color: \"{text}\" is no colour"))?;
                Ok(json!(c))
            }
            "focused" => {
                let (w, f) = with(|g| g.core.focused());
                let (pointer, entered) = with(|g| (g.core.pointer_mode(), g.core.entered()));
                Ok(json!({ "window": w.map(|k| k.1), "control": f.map(|k| k.1), "pointer": pointer,
                    "entered": entered.map(|k| k.1) }))
            }
            // (the pointer moved onto a node's middle (null: off every window), and what it hovers: a control's id)
            "hover" => {
                // (null: the pointer off the picture, over no window)
                let (p, flags) = match a {
                    J::Null => {
                        with(|g| g.pointer = None);
                        ([-100.0, -100.0], 0)
                    }
                    t => {
                        let key = self.target(t)?;
                        (with(|g| g.core.middle_of(key)).ok_or("game.ui.hover: it is not drawn")?, flag::POINTER_IN)
                    }
                };
                self.tick(&Input { flags, pointer: p, ..Input::default() });
                Ok(J::Null)
            }
            // (the player turns the mouse wheel over a node's middle (the pointer moved there first), or where the pointer
            //  is (null): { target, notches }, notches down positive)
            "wheel" => {
                let notches = a["notches"].as_f64().filter(|n| n.is_finite() && *n != 0.0 && n.abs() <= 100.0).ok_or(
                    "game.ui.wheel(target, notches): notches a number, down (up: negative), not 0, at most 100 either \
                     way",
                )?;
                let p = match &a["target"] {
                    J::Null => {
                        // (where the pointer was left, while on the picture: a drag may have ended off it)
                        let (p, size) = with(|g| (g.pointer, g.size));
                        #[allow(clippy::cast_precision_loss)]
                        let on = |p: &[f32; 2]| {
                            (0.0..size[0] as f32).contains(&p[0]) && (0.0..size[1] as f32).contains(&p[1])
                        };
                        p.filter(on).ok_or(
                            "game.ui.wheel(null): the pointer is off the picture: give a target, or hover() one",
                        )?
                    }
                    t => {
                        let key = self.target(t)?;
                        with(|g| g.core.middle_of(key)).ok_or("game.ui.wheel: it is not drawn")?
                    }
                };
                // (the UI's input has the wheel in lines, up positive, f32: a whole one a mouse's notch, which flings
                //  what scrolls; a fraction a touchpad's, followed 1:1. It goes with the next frame's present, as the
                //  renderer's does with its present's dt, which the touchpad's glide is reckoned over; turned again at
                //  the same place before that, the two add up, as the renderer's do)
                #[allow(clippy::cast_possible_truncation)]
                let lines = -notches as f32;
                let queued = with(|g| g.wheel);
                if queued.is_some_and(|(at, _)| at != p) {
                    return Err("game.ui.wheel: the wheel turned at another place since the last frame: step a frame \
                                between them (await game.frames(1))"
                        .into());
                }
                let total = queued.map_or(lines, |(_, before)| before + lines);
                // (the UI takes a delta whose fraction is at most 0.001 as whole notches: a fraction given, and its sum
                //  with the turn before, keep more than that in f32, as the UI gets them)
                let whole = |v: f32| v.fract().abs() <= 1e-3;
                if (notches.fract() != 0.0 && whole(lines)) || (total.fract() != 0.0 && whole(total)) {
                    return Err("game.ui.wheel: a fraction of a notch is a touchpad's move of more than 0.001 of a \
                                unit, as the UI gets it (f32; the UI takes less as whole notches)"
                        .into());
                }
                // (all checked: only now the pointer moves onto the target, then the turn waits for its frame)
                if !a["target"].is_null() {
                    self.tick(&Input { flags: flag::POINTER_IN, pointer: p, ..Input::default() });
                }
                with(|g| g.wheel = Some((p, total)));
                Ok(J::Null)
            }
            "hovered" => Ok(json!(with(|g| g.core.hovered()).map(|k| k.1))),
            // (the row the focus lights in the keys' and the pad's mode, by its id; null none)
            "litRow" => Ok(json!(with(|g| g.core.lit_row()).map(|k| k.1))),
            // (what the help card shows: { label, help }, null none)
            "help" => Ok(with(|g| {
                let o = g.core.output();
                json!({ "label": o.label.as_deref(), "help": o.help.as_deref() })
            })),
            // (the hints the page gives the controller bar now: [{ action, label, keyName? }])
            "hints" => {
                let h = with(|g| g.core.hints());
                Ok(J::Array(h.as_deref().unwrap_or_default().iter().map(|h| {
                    json!({ "action": h.action.name(), "label": &*h.label, "keyName": h.key_name.as_deref() })
                }).collect()))
            }
            // (the Choice open as a dropdown, its list's box and row height (target px) and its cursor; null: none)
            "dropdown" => {
                let d = with(|g| g.core.dropdown().zip(g.core.dropdown_cursor()));
                Ok(d.map_or(J::Null, |((k, r, row), c)| {
                    json!({ "control": k.1, "x": r[0], "y": r[1], "width": r[2] - r[0], "height": r[3] - r[1],
                        "row": row, "cursor": c })
                }))
            }
            // (the player clicks the open dropdown's option `index`)
            "pick" => {
                let i = a.as_u64().and_then(|i| usize::try_from(i).ok()).ok_or("game.ui.pick(index): an index")?;
                let p = with(|g| g.core.dropdown_option_at(i))
                    .ok_or("game.ui.pick: no dropdown open, or that option is scrolled out of its view")?;
                let at = |pressed, released, buttons| Input {
                    flags: flag::POINTER_IN,
                    pointer: p,
                    pressed,
                    released,
                    buttons,
                    ..Input::default()
                };
                self.tick(&at(0, 0, 0));
                self.tick(&at(button::LEFT, 0, button::LEFT));
                self.tick(&at(0, button::LEFT, 0));
                Ok(J::Null)
            }
            // (a Scroll's or List's offset now and where it eases to, virtual px)
            "scroll" => {
                let key = self.target(a)?;
                let (now, to) = with(|g| g.core.scroll_of(key));
                Ok(json!({ "offset": now, "target": to }))
            }
            // (the windows mounted, back to front; one closed by the player is open: false)
            "windows" => Ok(with(|g| g.core.windows())),
            // (each World root mounted and where the main thread placed it this frame: on the picture or not)
            "worlds" => Ok(with(|g| {
                let tree = g.core.tree();
                let roots = tree.as_array().cloned().unwrap_or_default();
                let out: Vec<J> = roots
                    .into_iter()
                    .filter(|r| r["surface"] == "world")
                    .map(|r| {
                        let key = (r["mod"].as_u64().unwrap_or(0) as u32, r["root"].as_u64().unwrap_or(0) as u32);
                        let p = g.worlds.get(&key).copied().flatten();
                        json!({
                            "mod": key.0, "root": r["node"], "visible": p.is_some(),
                            "fx": p.map_or(0.0, |p| p.fx), "fy": p.map_or(0.0, |p| p.fy),
                            "x": p.map_or(0.0, |p| p.fx * SIZE[0] as f32), "y": p.map_or(0.0, |p| p.fy * SIZE[1] as f32),
                            "depth": p.map_or(0.0, |p| p.depth), "alpha": p.map_or(0.0, |p| p.alpha),
                            "point": p.map(|p| json!({ "x": p.point[0], "y": p.point[1], "z": p.point[2] })),
                        })
                    })
                    .collect();
                J::Array(out)
            })),
            // (the map screens up and the map roots on them, as the main thread placed them this frame: each view's clip
            //  in target px, each root's view, each anchor's point in target px (the anchors not listed are hidden) and
            //  the box it is drawn in, and each side drawn and its box)
            "maps" => Ok(with(|g| {
                let size = [SIZE[0] as f32, SIZE[1] as f32];
                let view = |i: usize| {
                    g.map.views[i].map(|v| {
                        let c = game_ui::map::to_px(v.clip, size);
                        json!({ "clip": { "x": c[0], "y": c[1], "width": c[2] - c[0], "height": c[3] - c[1] },
                            "round": false, "alpha": v.alpha,
                            "cursor": v.cursor.map(|c| json!({ "x": c[0] * size[0], "y": c[1] * size[1] })) })
                    })
                };
                let tree = g.core.tree();
                let roots: Vec<J> = tree
                    .as_array()
                    .cloned()
                    .unwrap_or_default()
                    .into_iter()
                    .filter(|r| r["surface"] == "map")
                    .map(|r| {
                        let key = (r["mod"].as_u64().unwrap_or(0) as u32, r["root"].as_u64().unwrap_or(0) as u32);
                        let on = g
                            .map
                            .roots
                            .get(&key)
                            .map(|v| if *v == game_ui::map::view::PAUSE { "pause" } else { "minimap" });
                        // (this root's own anchors: the nodes of its tree, not its mod's other roots'; and its sides)
                        fn ids(n: &J, out: &mut std::collections::BTreeSet<u64>, sides: &mut Vec<u32>) {
                            if let Some(id) = n["id"].as_u64() {
                                out.insert(id);
                                if n["kind"] == "MapSide" {
                                    sides.push(id as u32);
                                }
                            }
                            for c in n["children"].as_array().into_iter().flatten() {
                                ids(c, out, sides);
                            }
                        }
                        let (mut mine, mut side_ids) = (std::collections::BTreeSet::new(), Vec::new());
                        ids(&r["node"], &mut mine, &mut side_ids);
                        // (where the node is drawn, target px: the box the map put it in; null while it is not drawn)
                        let drawn = |node: u32| {
                            g.core.map_box((key.0, node)).map_or(
                                J::Null,
                                |b| json!({ "x": b[0], "y": b[1], "width": b[2] - b[0], "height": b[3] - b[1] }),
                            )
                        };
                        let anchors: Vec<J> = g
                            .map
                            .anchors
                            .range((key.0, 0)..=(key.0, u32::MAX))
                            .filter(|((_, node), _)| mine.contains(&u64::from(*node)))
                            .map(|((_, node), p)| {
                                json!({ "node": node, "x": p[0] * size[0], "y": p[1] * size[1], "box": drawn(*node) })
                            })
                            .collect();
                        let sides: Vec<J> = side_ids
                            .into_iter()
                            .filter_map(|node| {
                                let b = drawn(node);
                                (!b.is_null()).then(|| json!({ "node": node, "box": b }))
                            })
                            .collect();
                        json!({ "mod": key.0, "root": r["node"], "on": on, "anchors": anchors, "sides": sides })
                    })
                    .collect();
                json!({ "pause": view(0), "minimap": view(1), "roots": roots })
            })),
            // (the player on a window: its close box pressed; its title bar dragged by { dx, dy }; its grip by them)
            "close" | "move" | "resize" => {
                // (the open debug page has a close box too: its bar moves nothing and it has no grip, its host's)
                let key = match Self::hosted_debug(&a["target"]).filter(|_| op == "close") {
                    Some(k) => k,
                    None => self.window(&a["target"])?,
                };
                if op != "resize" && !with(|g| g.core.has_title_bar(key)) {
                    return Err(if op == "close" {
                        "game.ui.close: the window has no title bar (titleBar false), so no close box: focus it and \
                         nav('back'), or press its own Close control"
                            .into()
                    } else {
                        "game.ui.move: the window has no title bar (titleBar false): the player cannot drag it; its \
                         place is its x, y or dock"
                            .into()
                    });
                }
                if op == "resize" && !with(|g| g.core.has_grip(key)) {
                    return Err("game.ui.resize: the window has no grip (not resizable, fullscreen, closed or popped \
                                out): the player cannot resize it"
                        .into());
                }
                let hs = with(|g| g.core.window_handles(key)).ok_or("game.ui: the window is not drawn")?;
                let at = match op {
                    // (where the player can press it: the part of the box on the game's picture, its middle; a box
                    //  wholly past the picture's edge, as a window moved off it, is no press of the player's)
                    "close" => {
                        let (b, size) = with(|g| (g.core.close_box_rect(key), g.size));
                        let b = b.ok_or("game.ui: the window is not drawn")?;
                        let on = [b[0].max(0.0), b[1].max(0.0), b[2].min(size[0] as f32), b[3].min(size[1] as f32)];
                        if on[0] >= on[2] || on[1] >= on[3] {
                            return Err("game.ui.close: the window's close box is off the game's picture: the player \
                                        cannot press it"
                                .into());
                        }
                        [(on[0] + on[2]) * 0.5, (on[1] + on[3]) * 0.5]
                    }
                    "move" => hs[0],
                    _ => hs[2],
                };
                let d = [a["dx"].as_f64().unwrap_or(0.0) as f32, a["dy"].as_f64().unwrap_or(0.0) as f32];
                let to = [at[0] + d[0], at[1] + d[1]];
                self.drag(at, if op == "close" { at } else { to });
                Ok(J::Null)
            }
            // (a click where no window is: the input given back to the game)
            "clickOutside" => {
                let p = with(|g| g.core.outside_windows()).ok_or("game.ui.clickOutside: the windows cover it all")?;
                self.drag(p, p);
                Ok(J::Null)
            }
            "canvas" => {
                let key = self.target(a)?;
                with(|g| g.core.canvas_of(key)).ok_or_else(|| "game.ui.canvas: not a Canvas".into())
            }
            // (an Image node's src, and its pixels' size once the UI thread has them)
            "imageOf" => {
                let key = self.target(a)?;
                let (src, size) = with(|g| g.core.image_of(key)).ok_or("game.ui.image: not an Image with a src")?;
                Ok(json!({ "src": &*src, "size": size }))
            }
            // (the hosted page now: its root's mod and id, null none)
            "hosted" => Ok(with(|g| g.core.hosted()).map_or(J::Null, |k| json!({ "mod": k.0, "root": k.1 }))),
            // (the menu round the hosted settings page: compact or not, and where its parts are, pixels, the controller
            //  bar shown (the keys' mode, as the menu opens): compact's card and help card pushed up above it)
            "menu" => Ok(with(|g| {
                let compact = g.compact;
                let m = Screen { bar: true, ..menu_screen(g.size, compact) };
                let r = |r: [f32; 4]| json!({ "x": r[0], "y": r[1], "width": r[2], "height": r[3] });
                let [x0, y0, x1, y1] = m.banner().tabs;
                json!({ "compact": compact, "density": m.density(), "card": r(m.card()), "help": r(m.help()),
                    "banner": r([0.0, 0.0, m.w, m.banner_h()]), "tabs": r([x0, y0, x1 - x0, y1 - y0]),
                    "hints": r(Screen { bar: true, ..m }.bar()) })
            })),
            "batches" => {
                let id = a.as_str().unwrap_or_default();
                let (n, last) = with(|g| g.batches.get(id).cloned()).unwrap_or((0, J::Null));
                Ok(json!({ "count": n, "last": last }))
            }
            "theme" => {
                // (the player's Menu theme: 0 Modern dark, 1 Classic, 2 Modern blue, then the tested mod's own in its
                // manifest's order; drawn so from the next present)
                let all = with(|g| g.themes);
                let n = a.as_i64().and_then(|n| i32::try_from(n).ok()).filter(|n| (0..all).contains(n));
                let n = n.ok_or(
                    "game.ui.theme(n): 0 Modern dark, 1 Classic, 2 Modern blue, then 3 on the mod's own themes",
                )?;
                with(|g| g.core.apply(Msg::Theme(n)));
                Ok(J::Null)
            }
            "snapshot" => {
                let png = with(|g| {
                    g.frame.as_ref().map(|f| game_ui::reference::render(f, &g.textures).png()).unwrap_or_default()
                });
                // (its bytes, which fake.js makes a Uint8Array: what the guide and the tests read)
                Ok(J::Array(png.into_iter().map(J::from).collect()))
            }
            _ => Err(format!("game.ui.{op}: not in the fake game")),
        }
    }

    /// The player presses the left button at `from`, moves to `to` and lets go there, a present each.
    fn drag(&self, from: [f32; 2], to: [f32; 2]) {
        let at = |p, pressed, released, buttons| Input {
            flags: flag::POINTER_IN,
            pointer: p,
            pressed,
            released,
            buttons,
            ..Input::default()
        };
        self.tick(&at(from, 0, 0, 0));
        self.tick(&at(from, button::LEFT, 0, button::LEFT));
        self.tick(&at(to, 0, 0, button::LEFT));
        self.tick(&at(to, 0, button::LEFT, 0));
    }

    /// A window: its root node (as tree() or windows() gives it, `{ mod, root }` or `{ mod, id }`), or its title.
    fn window(&self, a: &J) -> Result<(u32, u32), String> {
        let list = with(|g| g.core.windows());
        let all = list.as_array().cloned().unwrap_or_default();
        let key = |w: &J| Some((u32::try_from(w["mod"].as_u64()?).ok()?, u32::try_from(w["root"].as_u64()?).ok()?));
        let found = match a {
            J::String(t) => all.iter().find(|w| w["title"].as_str() == Some(t)),
            _ => {
                let root = a.get("root").or_else(|| a.get("id")).and_then(J::as_u64);
                all.iter().find(|w| w["mod"].as_u64() == a["mod"].as_u64() && w["root"].as_u64() == root)
            }
        };
        found.and_then(key).ok_or_else(|| format!("game.ui: no window {a}"))
    }

    // Direct test actions can address scrolled-out controls, but only on the active page.
    // A test may have just selected it without waiting for the next frame to host its visit.
    fn direct_target(&self, a: &J) -> Result<(u32, u32), String> {
        let key = self.target(a)?;
        if let Some(root) = with(|g| g.core.pause_root_of(key)) {
            self.tick(&Input::default());
            if with(|g| g.core.hosted()) != Some(root) {
                return Err("game.ui: control belongs to an inactive pause page".into());
            }
        }
        Ok(key)
    }

    /// The debug page hosted now, when `a` is it (`{ mod, root }`, as `game.ui.debugPage()` gives it): a Window its
    /// host lays out, in no list of the windows.
    fn hosted_debug(a: &J) -> Option<(u32, u32)> {
        let root = a.get("root").or_else(|| a.get("id")).and_then(J::as_u64);
        with(|g| g.core.hosted().filter(|_| g.host.as_ref().is_some_and(|h| h.surface == 2)))
            .filter(|k| a["mod"].as_u64() == Some(u64::from(k.0)) && root == Some(u64::from(k.1)))
    }

    fn target(&self, a: &J) -> Result<(u32, u32), String> {
        // (a node of the tree as tree() gives it, or { mod, id }: its mod's serial and its id)
        if let (Some(m), Some(id)) = (a["mod"].as_u64(), a["id"].as_u64()) {
            let pair = u32::try_from(m).ok().zip(u32::try_from(id).ok());
            return pair.ok_or_else(|| "game.ui: no such node".to_string());
        }
        if let Some(id) = a.as_u64().and_then(|v| u32::try_from(v).ok()) {
            let tree = with(|g| g.core.tree());
            let serial = tree
                .as_array()
                .and_then(|l| l.first())
                .and_then(|r| r["mod"].as_u64())
                .and_then(|v| u32::try_from(v).ok())
                .ok_or("game.ui: nothing is mounted")?;
            return Ok((serial, id));
        }
        let text = a.as_str().ok_or("game.ui: a target is a node id or a text shown")?;
        with(|g| g.core.find(text)).ok_or_else(|| format!("game.ui: no text \"{text}\" is shown"))
    }
}

/// The tested mod's Menu themes (its manifest's `themes`, read from its folder `root`) after the built-in three, as the
/// loader publishes them: a file that is no theme is left out (`mod check` says why).
pub fn themes(root: &std::path::Path, files: &[String]) {
    let added = files.iter().filter_map(|rel| {
        let name = rel.rsplit('/').next()?.strip_suffix(game_ui::theme::SUFFIX)?;
        let text = std::fs::read_to_string(root.join(rel)).ok()?;
        let theme = game_ui::theme::parse(&text).ok()?.theme;
        (!game_ui::theme::BUILTIN_IDS.contains(&name)).then_some(theme)
    });
    let all: Vec<_> = game_ui::theme::Theme::built_in().into_iter().chain(added).collect();
    with(|g| {
        g.themes = i32::try_from(all.len()).unwrap_or(3);
        g.core.apply(Msg::Themes(all.into()));
    });
}

/// The fake game's UI for a session: the last session's let go.
#[must_use]
pub fn new() -> Arc<FakeUi> {
    with(|g| *g = Inner::default());
    Arc::new(FakeUi)
}
