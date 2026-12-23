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
        let at =
            Begin { front: true, menu_key: i32::from(vk::INSERT), bound: (pad::EAST, pad::SOUTH), ..Begin::default() };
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
fn the_open_menu_key_is_any_key_and_none_leaves_insert_alone() {
    const F5: u16 = 0x74;
    let mut r = Rig::new();
    r.at.menu_key = 0;
    r.press(vk::INSERT);
    assert!(!r.tick(), "no key: Insert is the game's");
    assert_eq!(r.keys, [(vk::INSERT, 1)], "left to the game");
    r.keys.clear();
    r.press(vk::F1);
    assert!(r.tick(), "F1 always opens it");
    r.press(vk::F1);
    assert!(!r.tick());
    // (a press of a key from before it was chosen is no press of the shortcut)
    r.press(F5);
    assert!(!r.tick());
    r.at.menu_key = i32::from(F5);
    assert!(!r.tick(), "F5's press from before it was chosen: dropped");
    assert!(r.keys.is_empty());
    r.press(F5);
    assert!(r.tick(), "F5 opens it");
    let bit = |shell: &Shell, k: u16| shell.reserved[usize::from(k >> 5)] >> (k & 31) & 1;
    let shell = r.begin();
    r.frame(0, false);
    assert_eq!((bit(&shell, F5), bit(&shell, vk::INSERT), bit(&shell, vk::F1)), (1, 0, 1), "F5 and F1 are the menu's");
    r.press(F5);
    assert!(!r.tick(), "and closes it");
}

#[test]
fn esc_opens_it_only_where_the_shortcut_says() {
    let mut r = Rig::new();
    r.press(vk::ESCAPE);
    assert!(!r.tick());
    r.keys.clear();
    r.at.menu_esc = true;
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
        (1u32 << pad::GUIDE, 1u32 << pad::GUIDE),
        (1 << pad::LPADDLE1, 1 << pad::LPADDLE1),
        (1 << pad::RPADDLE1, 1 << pad::RPADDLE1),
        (0, 1 << pad::BACK | 1 << pad::START),
        (1 << pad::TOUCHPAD, 1 << pad::TOUCHPAD),
        (1 << pad::BACK | 1 << pad::RSTICK, 1 << pad::BACK | 1 << pad::RSTICK),
    ] {
        // (a chord as it is pressed; one button as it is let go)
        let one = row.count_ones() == 1;
        let mut r = Rig::new();
        r.at.menu_pad = row;
        r.at.pad = held;
        assert_eq!(r.tick(), !one, "chord {row:#x} held {held:#x}");
        assert_eq!(r.tick(), !one, "held: once");
        r.at.pad = 0;
        assert!(r.tick(), "chord {row:#x}: open");
        r.at.pad = held;
        assert_eq!(r.tick(), one, "second press closes only a chord");
        r.at.pad = 0;
        assert!(!r.tick(), "chord {row:#x}: pressed again, closed");
    }
    let mut r = Rig::new();
    r.at.pad = 1 << pad::GUIDE;
    assert!(!r.tick(), "Home opens nothing with no chord");
    // (a chord: its last input pressed with the others held; one of them alone opens nothing)
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::BACK | 1 << pad::RSTICK;
    r.at.pad = 1 << pad::BACK;
    assert!(!r.tick(), "Minus alone");
    r.at.pad |= 1 << pad::RSTICK;
    assert!(r.tick(), "then R3: pressed");
}

#[test]
fn the_touchpad_opens_it_only_as_the_controller_s_button() {
    // (#2623: a DualShock 4's or DualSense's touchpad click opened the menu at None and Home too)
    for row in [0, 1 << pad::GUIDE, 1 << pad::LPADDLE1, 1 << pad::RPADDLE1] {
        let mut r = Rig::new();
        r.at.menu_pad = row;
        r.at.pad = 1 << pad::TOUCHPAD;
        assert!(!r.tick(), "the touchpad opens nothing with the chord {row:#x}");
        r.at.pad = 0;
        assert!(!r.tick());
    }
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::TOUCHPAD;
    r.at.pad = 1 << pad::GUIDE;
    assert!(!r.tick(), "Home is the game's with the chord the touchpad");
    // (held as the chord changes to the touchpad: it opens the menu at its next click, not at once)
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::GUIDE;
    r.at.pad = 1 << pad::TOUCHPAD;
    assert!(!r.tick());
    r.at.menu_pad = 1 << pad::TOUCHPAD;
    assert!(!r.tick(), "held: no click yet");
    r.at.pad = 0;
    assert!(!r.tick());
    r.at.pad = 1 << pad::TOUCHPAD;
    assert!(!r.tick());
    r.at.pad = 0;
    assert!(r.tick(), "the next click opens it, let go");
}

/// One button as the Open menu shortcut (Start): the menu opens as it is let go with no other button pressed while
/// it was held, so a chord holding it with another (Start, then A) is that chord's, never the menu's.
#[test]
fn one_button_opens_it_let_go_alone_so_it_chords_with_others() {
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::START;
    r.at.pad = 1 << pad::START;
    assert!(!r.tick(), "Start down: not yet");
    r.at.pad |= 1 << pad::EAST;
    assert!(!r.tick(), "then A: a chord");
    r.at.pad = 0;
    assert!(!r.tick(), "let go: the chord's, not the menu's");
    r.at.pad = 1 << pad::START;
    assert!(!r.tick());
    r.at.pad = 0;
    assert!(r.tick(), "Start alone, let go: open");
    // (open: Start, then A, chooses in the menu and leaves it open; Start alone closes it, let go)
    r.at.pad = 1 << pad::START;
    r.tick();
    r.at.pad |= 1 << pad::EAST;
    r.tick();
    r.at.pad = 0;
    assert!(r.tick(), "still open");
    r.at.pad = 1 << pad::START;
    assert!(r.tick());
    r.at.pad = 0;
    assert!(!r.tick(), "Start alone, let go: closed");
}

/// The cold review's cases: what the one button's let-go must not take for a tap of it alone.
#[test]
fn the_one_buttons_let_go_is_no_second_toggle() {
    // (Select, then Start as the menu's button: Select with Start opens it once, Start's let-go leaves it open)
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::START;
    r.at.pad = 1 << pad::BACK;
    assert!(!r.tick());
    r.at.pad |= 1 << pad::START;
    assert!(r.tick(), "Select with Start: open");
    r.at.pad = 0;
    assert!(r.tick(), "Start let go: still open");
    // (the palette's chord ending on the menu's button: R, then Home)
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::GUIDE;
    r.at.palette_pad = 1 << pad::RSHOULDER | 1 << pad::GUIDE;
    r.at.pad = 1 << pad::RSHOULDER;
    assert!(!r.tick());
    r.at.pad |= 1 << pad::GUIDE;
    assert!(r.tick(), "the palette: open");
    r.at.pad = 0;
    assert!(r.tick(), "Home let go: still open");
    // (a stick turning while Start is held is no other button)
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::START;
    r.at.pad = 1 << pad::START;
    assert!(!r.tick());
    r.at.pad |= 1 << 22;
    assert!(!r.tick());
    r.at.pad = 0;
    assert!(r.tick(), "Start let go, the stick moved: open");
    // (the window left behind while Start is held: no let-go)
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::START;
    r.at.pad = 1 << pad::START;
    assert!(!r.tick());
    r.at.front = false;
    assert!(!r.tick(), "behind: nothing opens");
    r.at.front = true;
    r.at.pad = 0;
    assert!(!r.tick(), "back in front, let go: still nothing");
}

/// Start held as the window goes behind and still held as it comes back: no new press, so its let-go is no tap.
#[test]
fn the_one_button_held_through_the_window_behind_is_no_tap() {
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::START;
    r.at.pad = 1 << pad::START;
    assert!(!r.tick());
    r.at.front = false;
    assert!(!r.tick(), "behind");
    r.at.front = true;
    assert!(!r.tick(), "back in front, still held");
    r.at.pad = 0;
    assert!(!r.tick(), "then let go: nothing opens");
    r.at.pad = 1 << pad::START;
    r.tick();
    r.at.pad = 0;
    assert!(r.tick(), "its next tap opens it");
    // (pressed behind, held as the window comes back, let go in front: no tap either)
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::START;
    r.at.front = false;
    r.at.pad = 1 << pad::START;
    assert!(!r.tick(), "pressed behind");
    r.at.front = true;
    assert!(!r.tick(), "back in front, held");
    r.at.pad = 0;
    assert!(!r.tick(), "let go: nothing opens");
}

/// A mod's action fired on a chord holding Start (`plus+a`, the A tap between two presents): Start's let-go is the
/// chord's, not a tap of the menu's.
#[test]
fn a_chord_a_mod_fired_on_the_one_button_is_no_tap() {
    let mut r = Rig::new();
    r.at.menu_pad = 1 << pad::START;
    r.at.pad = 1 << pad::START;
    assert!(!r.tick());
    r.m.pad_chorded();
    assert!(!r.tick(), "still held");
    r.at.pad = 0;
    assert!(!r.tick(), "let go: the chord's, the menu stays shut");
    // (told as Start goes down, in the same present)
    r.at.pad = 1 << pad::START;
    r.m.pad_chorded();
    assert!(!r.tick());
    r.at.pad = 0;
    assert!(!r.tick(), "the same");
    r.at.pad = 1 << pad::START;
    r.tick();
    r.at.pad = 0;
    assert!(r.tick(), "Start alone again: open");
}

/// Home as Open menu and R3 + Home as Compact menu, the menu open: R3 then Home makes it compact, and Home's let-go
/// leaves it open.
#[test]
fn the_compact_menus_chord_on_the_one_button_leaves_the_menu_open() {
    let mut r = Rig::new();
    let home = 1u32 << pad::GUIDE;
    let chord = 1u32 << pad::RSTICK | home;
    r.at.menu_pad = home;
    r.press(vk::F1);
    assert!(r.tick());
    let present = |r: &mut Rig, pad: u32| {
        r.at.pad = pad;
        r.begin();
        r.frame(0, false);
        let input = Input { pad, compact_pad: chord, bound: (pad::EAST, pad::SOUTH), ..Input::default() };
        let compact = r.m.present(&input, &|_| false, &|_| true).nav & nav::COMPACT != 0;
        (compact, r.m.is_open())
    };
    assert_eq!(present(&mut r, 1 << pad::RSTICK), (false, true), "R3");
    assert_eq!(present(&mut r, chord), (true, true), "then Home: compact");
    assert_eq!(present(&mut r, 1 << pad::RSTICK), (false, true), "Home let go: still open");
    assert_eq!(present(&mut r, 0), (false, true));
    assert_eq!(present(&mut r, home), (false, true));
    assert_eq!(present(&mut r, 0), (false, false), "Home alone, let go: closed");
}

#[test]
fn a_text_field_does_not_hold_the_controller_in_the_menu() {
    // (#3028, #3129: the controller's menu button and Select+Start close it while a field has the keyboard)
    for (row, held) in [
        (1u32 << pad::GUIDE, 1u32 << pad::GUIDE),
        (1 << pad::LPADDLE1, 1 << pad::LPADDLE1),
        (1 << pad::RPADDLE1, 1 << pad::RPADDLE1),
        (1 << pad::TOUCHPAD, 1 << pad::TOUCHPAD),
        (0, 1 << pad::BACK | 1 << pad::START),
    ] {
        let mut r = Rig::new();
        r.press(vk::F1);
        r.tick();
        r.begin();
        r.frame(out::TEXT, false);
        r.at.menu_pad = row;
        r.at.pad = held;
        r.begin();
        r.frame(out::TEXT, false);
        r.at.pad = 0;
        r.begin();
        assert!(!r.m.is_open(), "chord {row:#x} held {held:#x}, let go");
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
    for (row, held) in [
        (1u32 << pad::GUIDE, 1u32 << pad::GUIDE),
        (1 << pad::LPADDLE1, 1 << pad::LPADDLE1),
        (1 << pad::RPADDLE1, 1 << pad::RPADDLE1),
        (1 << pad::TOUCHPAD, 1 << pad::TOUCHPAD),
    ] {
        let mut r = Rig::new();
        r.press(vk::F1);
        r.tick();
        r.begin();
        r.frame(out::FOCUS | out::LISTENS | out::LISTENS_PAD, false);
        r.at.menu_pad = row;
        r.at.pad = held;
        r.begin();
        assert!(r.m.is_open(), "chord {row:#x}: a pad Keybind takes it");
        // (let go, the field done: its next press, let go, closes the menu)
        r.at.pad = 0;
        r.begin();
        r.frame(out::FOCUS, false);
        r.at.pad = held;
        r.begin();
        r.frame(out::FOCUS, false);
        r.at.pad = 0;
        r.begin();
        assert!(!r.m.is_open(), "chord {row:#x}: the menu's again");
    }
}

#[test]
fn the_ui_hears_the_controller_s_buttons_only_with_the_game_in_front() {
    let i = Input {
        keys: &[],
        typed: false,
        pressed: 0,
        compact_key: 0,
        compact_pad: 0,
        pad: 0,
        bound: (pad::EAST, pad::SOUTH),
        popout_focused: false,
        nintendo: false,
        places: [0; 6],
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
fn the_compact_menu_s_chord_acts_as_it_is_pressed() {
    let mut r = Rig::new();
    r.press(vk::F1);
    r.tick();
    r.begin();
    let chord = 1u32 << pad::LSHOULDER | 1 << pad::RSHOULDER;
    let mut present = |pad: u32, flags: u32| {
        r.frame(flags, false);
        let input = Input { pad, compact_pad: chord, bound: (pad::EAST, pad::SOUTH), ..Input::default() };
        r.m.present(&input, &|_| false, &|_| true).nav & nav::COMPACT != 0
    };
    assert!(!present(1 << pad::LSHOULDER, 0), "L alone");
    assert!(present(chord, 0), "then R: pressed");
    assert!(!present(chord, 0), "held: once");
    assert!(!present(0, 0));
    assert!(!present(chord, out::FOCUS | out::LISTENS | out::LISTENS_PAD), "a pad Keybind listening takes it");
}

#[test]
fn the_palette_s_key_or_chord_opens_the_menu_at_the_palette() {
    const F2: u16 = 0x71;
    let mut r = Rig::new();
    r.at.palette_key = i32::from(F2);
    r.at.palette_pad = 1 << pad::LSTICK | 1 << pad::RSTICK;
    r.press(F2);
    assert!(r.tick(), "F2 opens it");
    assert_eq!(r.m.palette_opened(), 1, "at the palette");
    r.press(F2);
    assert!(r.tick(), "open: F2 neither closes it nor opens the palette again");
    assert_eq!(r.m.palette_opened(), 1);
    r.press(vk::F1);
    assert!(!r.tick());
    r.at.pad = 1 << pad::LSTICK | 1 << pad::RSTICK;
    assert!(r.tick(), "the chord opens it");
    assert_eq!(r.m.palette_opened(), 2);
    r.press(vk::F1);
    assert!(!r.tick());
    r.press(vk::INSERT);
    assert!(r.tick(), "the Open menu key opens it");
    assert_eq!(r.m.palette_opened(), 2, "not at the palette");
}

/// Open, a shortcut on one of the menu's own keys or buttons is the menu's: Enter or Confirm as Open menu opens it in
/// play, then chooses rows (it neither closes it nor is kept from the UI); F1, Esc and Select with Start still close it.
#[test]
fn a_shortcut_on_the_menus_own_input_leaves_it_to_the_open_menu() {
    const ENTER: u16 = 0x0D;
    let bit = |shell: &Shell, k: u16| shell.reserved[usize::from(k >> 5)] >> (k & 31) & 1;
    let mut r = Rig::new();
    r.at.menu_key = i32::from(ENTER);
    r.press(ENTER);
    assert!(r.tick(), "Enter opens it");
    r.press(ENTER);
    let shell = r.begin();
    r.frame(0, false);
    assert!(r.m.is_open(), "open: Enter chooses a row");
    assert_eq!(r.keys, [(ENTER, 1)], "left in the queue for the UI");
    assert_eq!(bit(&shell, ENTER), 0, "and not kept from it");
    r.keys.clear();
    r.press(vk::F1);
    assert!(!r.tick(), "F1 closes it");
    // (AZERTY's previous tab is A, at Q's place; its Q is the menu's Left, no tab)
    let mut r = Rig::new();
    (r.at.places, r.at.menu_key) = (*b"ZQSDAR", i32::from(b'A'));
    r.press(b'A'.into());
    assert!(r.tick(), "A opens it");
    r.press(b'A'.into());
    assert!(r.tick(), "open: A changes the tab");
    r.at.places = [0; 6];
    assert!(!r.tick(), "on QWERTY it closes it");
    // (the palette's key: in play only)
    let mut r = Rig::new();
    r.at.palette_key = i32::from(ENTER);
    r.press(vk::F1);
    assert!(r.tick());
    r.press(ENTER);
    let shell = r.begin();
    r.frame(0, false);
    assert_eq!((r.keys.as_slice(), bit(&shell, ENTER)), ([(ENTER, 1)].as_slice(), 0), "the palette's Enter, open");
    // (the controller: Confirm alone as Open menu)
    for (row, closes) in [
        (1u32 << pad::EAST, false),
        (1 << 11, false),
        (1 << pad::RSHOULDER, false),
        (1 << pad::GUIDE, true),
        (1 << pad::EAST | 1 << pad::SOUTH, true),
    ] {
        let mut r = Rig::new();
        r.at.menu_pad = row;
        r.at.pad = row;
        assert_eq!(r.tick(), row.count_ones() > 1, "{row:#x}: a chord opens it as pressed, one button as let go");
        r.at.pad = 0;
        assert!(r.tick(), "{row:#x} opens it");
        r.at.pad = row;
        r.tick();
        r.at.pad = 0;
        assert_eq!(r.tick(), !closes, "{row:#x}, open");
        r.at.pad = 1 << pad::BACK | 1 << pad::START;
        if r.m.is_open() {
            assert!(!r.tick(), "{row:#x}: Select with Start closes it");
        }
    }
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
        assert!(menu_uses(key, [0; 6]), "{key:#x}");
    }
    assert!(!menu_uses(0xA1, [0; 6]));
    // (AZERTY: Z Q S D move and A R change the tab, so a Compact menu key on Z keeps its move, and one on W, a letter
    //  the menu leaves there, makes the menu compact)
    let azerty = *b"ZQSDAR";
    assert!(menu_uses(i32::from(b'Z'), azerty) && menu_uses(i32::from(b'A'), azerty), "AZERTY's moves and tabs");
    assert!(!menu_uses(i32::from(b'W'), azerty), "W is a letter on AZERTY's menu");
    assert!(same_key(0xA0, 0x10) && same_key(0xA1, 0x10) && !same_key(0xA0, 0xA1));
}

#[test]
fn menu_face_overrides_keep_the_gameplay_bindings_as_fallback() {
    let nintendo = (pad::EAST, pad::SOUTH);
    let pc = (pad::SOUTH, pad::EAST);
    for (a, b) in [nintendo, pc, (pad::NORTH, pad::WEST), (-1, -1)] {
        assert_eq!(menu_face_buttons(a, b, 0, 0), confirm_back(a, b));
        assert_eq!(menu_face_buttons(a, b, 1, 2), pc);
        assert_eq!(menu_face_buttons(a, b, -1, 99), confirm_back(a, b));
    }
    assert_eq!(menu_face_buttons(nintendo.0, nintendo.1, 0, 2), pc);
    assert_eq!(menu_face_buttons(nintendo.0, nintendo.1, 1, 0), pc);
    assert_eq!(menu_face_buttons(nintendo.0, nintendo.1, 3, 3), (pad::WEST, pad::EAST));
    assert_eq!(menu_face_buttons(9, pad::SOUTH, 4, 0), (pad::NORTH, pad::SOUTH), "A on a shoulder");
    assert_eq!(menu_face_buttons(nintendo.0, nintendo.1, 0, 0), nintendo, "reset both rows");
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
fn hosted_insert_scripts_use_the_selected_physical_buttons() {
    let mut r = Rig::new();
    r.at.bound = (pad::WEST, pad::NORTH);
    r.press(vk::F1);
    assert!(r.tick());
    r.m.script = Script::new("0:PADW,0:PADN,0:ENTER,0:ESC");
    for expected in [nav::CONFIRM, nav::BACK, nav::CONFIRM, nav::BACK] {
        r.begin();
        assert_eq!(r.m.script_nav, expected);
    }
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
    r.at.menu_esc = true;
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
    r.at.menu_esc = true;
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

#[test]
fn compact_uses_insert_positions_only_while_insert_has_focus() {
    let mut r = Rig::new();
    r.press(vk::F1);
    r.tick();
    r.begin();
    r.frame(0, false);
    // Confirm occupies the usual top position, so Compact moves to the left.
    let mut press_compact = |popout_focused| {
        let released = Input { bound: (pad::NORTH, pad::EAST), popout_focused, ..Input::default() };
        r.m.present(&released, &|_| false, &|_| true);
        r.frame(0, false);
        let pressed = Input { pad: 1 << pad::WEST, ..released };
        let compact = r.m.present(&pressed, &|_| false, &|_| true).nav & nav::COMPACT != 0;
        r.frame(0, false);
        compact
    };
    assert!(press_compact(false), "the displayed Compact button works in Insert");
    assert!(!press_compact(true), "a fresh press does not toggle Insert while the pop-out has focus");
    assert!(press_compact(false), "the Compact button works again when focus returns");
}
