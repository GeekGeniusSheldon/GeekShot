use super::*;

/// A menu with the host's keys and pads as a test presses them.
struct Rig {
    m: Menu,
    keys: Vec<(u16, i32)>,
    mods: String,
    at: Begin,
}

impl Rig {
    fn new() -> Self {
        let at = Begin { front: true, shortcut: 0, bound: (pad::EAST, pad::SOUTH), ..Begin::default() };
        Self { m: Menu::new(None), keys: Vec::new(), mods: String::new(), at }
    }

    fn press(&mut self, key: u16) {
        self.keys.push((key, 1));
    }

    fn begin(&mut self) -> Shell {
        let (keys, mods) = (&mut self.keys, self.mods.clone());
        let mut take = |k: u16| keys.iter().position(|&(q, _)| q == k).map_or(0, |i| keys.remove(i).1);
        self.m.begin(&self.at, &mut take, &|| mods.clone())
    }

    /// A present after [`Rig::begin`]: its frame has the page when the menu hosts one.
    fn frame(&mut self, flags: u32, back: bool) -> Option<(bool, bool)> {
        let hosted = self.m.hosted_page().is_some();
        let mouse = self.m.presented(hosted, flags, back, "");
        if let Some((free, _)) = mouse {
            self.m.mouse_told(free);
        }
        mouse
    }

    fn tick(&mut self) -> bool {
        self.begin();
        self.frame(0, false);
        self.m.is_open()
    }
}

#[test]
fn f1_and_insert_open_and_close_it() {
    for key in [vk::F1, vk::INSERT] {
        let mut r = Rig::new();
        r.press(key);
        assert!(r.tick());
        assert!(r.tick(), "it stays open");
        r.press(key);
        assert!(!r.tick());
    }
}

#[test]
fn the_f1_shortcut_leaves_insert_alone() {
    let mut r = Rig::new();
    r.at.shortcut = SHORTCUT_F1;
    r.press(vk::INSERT);
    assert!(!r.tick());
    assert!(r.keys.is_empty(), "taken all the same: no old press toggles it after the row changes");
    r.press(vk::F1);
    assert!(r.tick());
}

#[test]
fn esc_opens_it_only_where_the_shortcut_says() {
    let mut r = Rig::new();
    r.press(vk::ESCAPE);
    assert!(!r.tick());
    r.keys.clear();
    r.at.shortcut = SHORTCUT_ESC;
    r.press(vk::ESCAPE);
    r.begin();
    assert!(r.m.is_open());
    assert_eq!(r.frame(0, false), Some((true, true)), "the window is told Esc had let its mouse go");
    // (open with its page: Esc is the page's, left in the queue for the renderer)
    r.press(vk::ESCAPE);
    assert!(r.tick());
    assert_eq!(r.keys, [(vk::ESCAPE, 1)]);
}

#[test]
fn a_window_press_needs_the_focus_the_bridge_s_does_not() {
    let mut r = Rig::new();
    r.at.front = false;
    r.press(vk::F1);
    assert!(!r.tick());
    r.keys.push((vk::F1, PRESS_BRIDGE));
    assert!(r.tick());
}

#[test]
fn a_text_field_keeps_insert() {
    let mut r = Rig::new();
    r.press(vk::F1);
    r.tick();
    r.begin();
    r.frame(out::TEXT, false);
    r.press(vk::INSERT);
    r.begin();
    assert!(r.m.is_open(), "Insert neither closes the menu while a field is typed into");
    r.frame(out::TEXT, false);
    r.press(vk::F1);
    r.begin();
    assert!(!r.m.is_open(), "F1 still does");
}

#[test]
fn the_controller_s_button_the_chord_and_the_touchpad() {
    for (row, held) in [
        (1, 1u32 << pad::GUIDE),
        (2, 1 << pad::LPADDLE1),
        (3, 1 << pad::RPADDLE1),
        (0, 1 << pad::BACK | 1 << pad::START),
        (4, 1 << pad::TOUCHPAD),
    ] {
        let mut r = Rig::new();
        r.at.menu_button = row;
        r.at.pad = held;
        assert!(r.tick(), "row {row} held {held:#x}");
        assert!(r.tick(), "held: once");
        r.at.pad = 0;
        assert!(r.tick());
        r.at.pad = held;
        assert!(!r.tick());
    }
    let mut r = Rig::new();
    r.at.pad = 1 << pad::GUIDE;
    assert!(!r.tick(), "Home opens nothing with the row Off");
}

#[test]
fn the_touchpad_opens_it_only_as_the_controller_s_button() {
    // (#2623: a DualShock 4's or DualSense's touchpad click opened the menu at None and Home too)
    for row in [0, 1, 2, 3, 5, -1] {
        let mut r = Rig::new();
        r.at.menu_button = row;
        r.at.pad = 1 << pad::TOUCHPAD;
        assert!(!r.tick(), "the touchpad opens nothing with the row at {row}");
        r.at.pad = 0;
        assert!(!r.tick());
    }
    let mut r = Rig::new();
    r.at.menu_button = 4;
    r.at.pad = 1 << pad::GUIDE;
    assert!(!r.tick(), "Home is the game's with the row at Touchpad");
    // (held as the row changes to Touchpad: it opens the menu at its next click, not at once)
    let mut r = Rig::new();
    r.at.menu_button = 1;
    r.at.pad = 1 << pad::TOUCHPAD;
    assert!(!r.tick());
    r.at.menu_button = 4;
    assert!(!r.tick(), "held: no click yet");
    r.at.pad = 0;
    assert!(!r.tick());
    r.at.pad = 1 << pad::TOUCHPAD;
    assert!(r.tick(), "the next click opens it");
}

#[test]
fn a_text_field_does_not_hold_the_controller_in_the_menu() {
    // (#3028, #3129: the controller's menu button and Select+Start close it while a field has the keyboard)
    for (row, held) in [
        (1, 1u32 << pad::GUIDE),
        (2, 1 << pad::LPADDLE1),
        (3, 1 << pad::RPADDLE1),
        (4, 1 << pad::TOUCHPAD),
        (0, 1 << pad::BACK | 1 << pad::START),
    ] {
        let mut r = Rig::new();
        r.press(vk::F1);
        r.tick();
        r.begin();
        r.frame(out::TEXT, false);
        r.at.menu_button = row;
        r.at.pad = held;
        r.begin();
        assert!(!r.m.is_open(), "row {row} held {held:#x}");
    }
}

#[test]
fn select_with_start_is_a_pad_keybind_s_chord_while_it_listens() {
    let chord = 1u32 << pad::BACK | 1 << pad::START;
    let mut r = Rig::new();
    r.press(vk::F1);
    r.tick();
    r.begin();
    r.frame(out::FOCUS | out::LISTENS | out::LISTENS_PAD, false);
    r.at.pad = chord;
    r.begin();
    assert!(r.m.is_open(), "a pad Keybind takes Minus with Plus");
    // (a key Keybind listening: the chord closes it, as before)
    let mut r = Rig::new();
    r.press(vk::F1);
    r.tick();
    r.begin();
    r.frame(out::FOCUS | out::LISTENS, false);
    r.at.pad = chord;
    r.begin();
    assert!(!r.m.is_open());
}

#[test]
fn the_controller_s_menu_button_is_a_pad_keybind_s_while_it_listens() {
    for (row, held) in
        [(1, 1u32 << pad::GUIDE), (2, 1 << pad::LPADDLE1), (3, 1 << pad::RPADDLE1), (4, 1 << pad::TOUCHPAD)]
    {
        let mut r = Rig::new();
        r.press(vk::F1);
        r.tick();
        r.begin();
        r.frame(out::FOCUS | out::LISTENS | out::LISTENS_PAD, false);
        r.at.menu_button = row;
        r.at.pad = held;
        r.begin();
        assert!(r.m.is_open(), "row {row}: a pad Keybind takes it");
        // (let go, the field done: its next press closes the menu)
        r.at.pad = 0;
        r.begin();
        r.frame(out::FOCUS, false);
        r.at.pad = held;
        r.begin();
        assert!(!r.m.is_open(), "row {row}: the menu's again");
    }
}

#[test]
fn the_ui_hears_the_controller_s_buttons_only_with_the_game_in_front() {
    let i = Input {
        keys: &[],
        typed: false,
        pressed: 0,
        compact_key: 0,
        pad: 0,
        bound: (pad::EAST, pad::SOUTH),
        nintendo: false,
    };
    let (down, counts) = (|_| false, |_| true);
    let mut r = Rig::new();
    r.begin();
    r.frame(0, false);
    assert!(!r.m.present(&i, &down, &counts).pad_held, "in play: the game's");
    r.frame(out::FOCUS | out::LISTENS | out::LISTENS_PAD, false);
    let p = r.m.present(&i, &down, &counts);
    assert!(p.pad_held && !p.pad_lost, "a pad Keybind listening");
    r.at.front = false;
    r.begin();
    let p = r.m.present(&i, &down, &counts);
    assert!(!p.pad_held, "in the background: not the player's here");
    assert!(p.pad_lost, "lost, not let go: the Keybind stops with no change");
    // (headless: no window to be in front of, nothing lost)
    r.at.offscreen = true;
    r.begin();
    assert!(!r.m.present(&i, &down, &counts).pad_lost);
    let mut r = Rig::new();
    r.press(vk::F1);
    r.tick();
    assert!(r.m.present(&i, &down, &counts).pad_held, "the menu open");
}

#[test]
fn the_page_s_back_closes_it_and_a_held_close_asks_first() {
    let mut r = Rig::new();
    r.press(vk::F1);
    r.tick();
    r.begin();
    r.frame(0, true);
    assert!(!r.m.is_open());

    r.press(vk::F1);
    r.tick();
    r.m.hold_close(true);
    r.begin();
    r.frame(0, true);
    assert!(r.m.is_open() && r.m.close_asked(), "the game's question first");
    r.press(vk::F1);
    assert!(r.tick(), "F1 asks too");
    r.m.close();
    assert!(!r.m.close_asked());
    assert!(!r.tick(), "the question answered: closed");
    r.m.hold_close(false);
}

#[test]
fn the_game_s_open_opens_it_once_and_leaves_an_open_one() {
    let mut r = Rig::new();
    r.m.open();
    assert!(r.tick(), "opened as its key opens it");
    r.m.open();
    assert!(r.tick(), "already open: it does not toggle shut");
    r.press(vk::F1);
    assert!(!r.tick());
    assert!(!r.tick(), "an open asked while it was open is not kept");
}

#[test]
fn without_a_page_esc_the_pad_s_back_and_a_right_click_close_it() {
    let open = || {
        let mut r = Rig::new();
        r.press(vk::F1);
        r.begin();
        r.m.presented(false, 0, false, "");
        r
    };
    let mut r = open();
    r.press(vk::ESCAPE);
    r.begin();
    assert!(!r.m.is_open());
    let mut r = open();
    r.at.pad = 1 << pad::SOUTH;
    r.begin();
    assert!(!r.m.is_open(), "the button B is bound to");
    let mut r = open();
    r.begin();
    r.m.present(&Input { pressed: 2, ..Input::default() }, &|_| false, &|_| true);
    assert!(!r.m.is_open());
}

#[test]
fn a_permission_prompt_opens_it_once() {
    let mut r = Rig::new();
    r.at.prompt = 7;
    assert!(r.tick(), "opened for it");
    assert!(r.tick());
    r.at.prompt = 0;
    assert!(!r.tick(), "answered: closed again");

    r.at.prompt = 8;
    assert!(r.tick());
    r.press(vk::F1);
    assert!(!r.tick(), "the player's close stands");
    assert!(!r.tick(), "not opened again while it waits");

    r.press(vk::F1);
    r.tick();
    r.at.prompt = 0;
    assert!(r.tick(), "the player's own open is not closed by an answer");
}

#[test]
fn a_mod_s_debug_page_by_its_key_and_from_the_menu() {
    let mut r = Rig::new();
    r.mods = "a/mod\t118\t119\nb/mod\t\n".into();
    let shell = r.begin();
    assert!(shell.reserved[3] & 1 << (118 & 31) != 0, "its key is the game's while the menu is closed");
    r.frame(0, false);
    r.press(118);
    assert!(r.begin().debug);
    assert_eq!(r.m.hosted_page(), Some(Hosted { mod_id: "a/mod".into(), surface: 2 }));
    r.frame(0, true);
    assert_eq!(r.m.hosted_page(), None, "Back closes it");

    r.press(vk::F1);
    r.tick();
    r.m.debug_open("c/mod");
    assert!(!r.tick(), "Open debug page closes the menu");
    assert_eq!(r.m.hosted_page(), Some(Hosted { mod_id: "c/mod".into(), surface: 2 }));
}

#[test]
fn the_mouse_is_let_go_for_the_menu_and_for_a_focused_window() {
    let mut r = Rig::new();
    r.press(vk::F1);
    r.begin();
    assert_eq!(r.frame(0, false), Some((true, false)));
    r.press(vk::F1);
    r.begin();
    assert_eq!(r.frame(out::FOCUS, false), None, "a window still has it");
    r.begin();
    assert_eq!(r.frame(0, false), Some((false, false)));
    r.begin();
    assert_eq!(r.frame(out::FOCUS | out::PASS_INPUT, false), None, "a window that passes input leaves it");
}

#[test]
fn the_compact_key_acts_when_let_go_alone() {
    let mut r = Rig::new();
    r.press(vk::F1);
    r.tick();
    r.begin();
    let present = |r: &mut Rig, down: bool, keys: &[u16]| {
        let input = Input { keys, compact_key: 0xA1, ..Input::default() };
        r.m.present(&input, &|k| down && k == 0xA1, &|_| true).nav & nav::COMPACT != 0
    };
    assert!(!present(&mut r, true, &[]));
    assert!(present(&mut r, false, &[]));
    assert!(!present(&mut r, true, &[9]), "Right Shift+Tab is Shift+Tab");
    assert!(!present(&mut r, false, &[]));
}

#[test]
fn compact_and_confirm_buttons() {
    assert_eq!(confirm_back(pad::EAST, pad::SOUTH), (pad::EAST, pad::SOUTH), "the Nintendo layout");
    assert_eq!(confirm_back(pad::SOUTH, pad::EAST), (pad::SOUTH, pad::EAST), "Xbox / PC");
    assert_eq!(confirm_back(-1, -1), (pad::SOUTH, pad::EAST));
    assert_eq!(confirm_back(pad::EAST, pad::EAST), (pad::EAST, pad::SOUTH));
    assert_eq!(confirm_back(9, 10), (pad::SOUTH, pad::EAST), "not face buttons");
    assert_eq!(compact_button(false, pad::SOUTH, pad::EAST), pad::NORTH);
    assert_eq!(compact_button(true, pad::EAST, pad::SOUTH), pad::WEST);
    assert_eq!(compact_button(true, pad::WEST, pad::SOUTH), pad::NORTH);
    for key in [0x1B, 0x25, 0x2D, 0x70, i32::from(b'W')] {
        assert!(menu_uses(key), "{key:#x}");
    }
    assert!(!menu_uses(0xA1));
    assert!(same_key(0xA0, 0x10) && same_key(0xA1, 0x10) && !same_key(0xA0, 0xA1));
}

#[test]
fn the_menu_s_unit() {
    let (u, margin, share) = unit(720.0, 2);
    assert!((u - 0.9).abs() < 1e-6 && (margin - 18.0).abs() < 1e-4 && (share - 1.0).abs() < 1e-6);
    let (u, margin, _) = unit(1440.0, 3);
    assert!((u - 2.4).abs() < 1e-6 && (margin - 72.0).abs() < 1e-4);
    assert!((unit(720.0, 0).0 - 0.9).abs() < 1e-6, "an options file's old 0 is Medium");
    assert!((unit(720.0, 1).0 - 0.78).abs() < 1e-6);
}

#[test]
fn a_test_s_script() {
    let mut s = Script::new("1:INS,2.5:DOWN,2.5:PADE");
    assert_eq!(s.tick(0, false), None);
    assert_eq!(s.tick(900_000_000, false), None);
    assert_eq!(s.tick(1_000_000_000, false), Some(("INS".into(), 1.0)));
    assert_eq!(s.tick(2_500_000_000, false), Some(("DOWN".into(), 2.5)));
    assert_eq!(s.tick(2_500_000_000, false), Some(("PADE".into(), 2.5)));
    assert_eq!(s.tick(9_000_000_000, false), None);

    let mut s = Script::new("confirm:1:ENTER");
    assert_eq!(s.tick(5_000_000_000, false), None, "waits for the preview's question");
    assert_eq!(s.tick(6_000_000_000, true), None);
    assert_eq!(s.tick(7_000_000_000, false), Some(("ENTER".into(), 1.0)));
}

#[test]
fn the_control_bridge_s_status() {
    let mut r = Rig::new();
    let state = |r: &Rig| serde_json::from_str::<serde_json::Value>(&r.m.control_state()).unwrap();
    assert_eq!(state(&r), serde_json::json!({"menu_open": false, "hosted": null, "focus": null, "ui_focus": false}));
    r.press(vk::F1);
    r.begin();
    r.m.presented(true, 0, false, "tabs");
    assert_eq!(
        state(&r),
        serde_json::json!({"menu_open": true, "hosted": MENU_MOD, "focus": "tabs", "ui_focus": false})
    );
}

#[test]
fn esc_still_works_with_a_debug_page_that_nothing_hosts() {
    // (the menu closed: the key asked for a page its mod never mounts)
    let mut r = Rig::new();
    r.at.shortcut = SHORTCUT_ESC;
    r.mods = "c/mod\t118\n".to_owned();
    r.press(118);
    assert!(r.begin().debug);
    r.m.presented(false, 0, false, "");
    r.press(vk::ESCAPE);
    assert!(r.tick(), "Esc opens the menu");
    // (and open over it with no page of the menu's: Esc closes it)
    r.m.presented(false, 0, false, "");
    r.press(vk::ESCAPE);
    r.begin();
    assert!(!r.m.is_open());
    // (a debug page that is up hears Esc itself)
    let mut r = Rig::new();
    r.at.shortcut = SHORTCUT_ESC;
    r.mods = "c/mod\t118\n".to_owned();
    r.press(118);
    r.tick();
    r.press(vk::ESCAPE);
    assert!(!r.tick());
    assert_eq!(r.keys, [(vk::ESCAPE, 1)], "left for the page");
}

#[test]
fn the_menus_other_keys_make_the_prompts_name_keys_in_play_too() {
    let mut r = Rig::new();
    r.at.list_keys = 1;
    assert!(r.begin().keys_used);
    assert!(!r.begin().keys_used, "held, not pressed again");
    r.at.list_keys = 0;
    assert!(!r.begin().keys_used);
    r.at.front = false;
    r.at.list_keys = 1;
    assert!(!r.begin().keys_used);
}
