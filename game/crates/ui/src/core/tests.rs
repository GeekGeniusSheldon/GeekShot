use serde_json::{Value, json};

use super::*;
use crate::input::nav as navb;
use crate::shadow::{Grants, Shadow};

const ALL: Grants = Grants { hud: true, window: true, settings: true, world: true };

struct Ui {
    core: Core,
    shadow: Shadow,
}

impl Ui {
    fn new() -> Self {
        Self { core: Core::new(), shadow: Shadow::default() }
    }

    fn commit(&mut self, b: Value) {
        let changes = self.shadow.commit(&b, ALL, &|_| Ok(())).expect("a batch the main thread keeps");
        self.core.apply(Msg::Batch { mod_serial: 1, id: Arc::from("test"), name: Arc::from("Test"), changes });
    }

    fn tick(&mut self, i: &Input) -> Option<Frame> {
        self.core.tick(i, 1920, 1080)
    }
}

#[test]
fn an_idle_tree_makes_no_frame_and_paints_nothing() {
    let mut u = Ui::new();
    u.commit(json!([["style", 1, {"padding": 8, "background": "$surface", "borderRadius": 6}],
        ["create", 1, "Box", {"style": 1}], ["create", 2, "Text", null], ["insert", 1, 2, 0], ["text", 2, "Hello"],
        ["mount", 1, "hud", {"region": "top-left"}]]));
    let idle = Input::default();
    let f = u.tick(&idle).expect("the first frame");
    assert!(!f.list.quads.is_empty(), "a box and glyphs");
    let painted = u.core.work.paints;
    for _ in 0..100 {
        assert!(u.tick(&idle).is_none());
    }
    assert_eq!(u.core.work.paints, painted, "nothing painted again");
    assert_eq!(u.core.work.idle, 100);
    u.commit(json!([["text", 2, "Hello again"]]));
    assert!(u.tick(&idle).is_some());
    assert_eq!(u.core.work.paints, painted + 1, "the one root painted again");
}

#[test]
fn a_box_is_laid_out_by_its_style() {
    let mut u = Ui::new();
    u.commit(json!([["style", 1, {"size": {"width": 300, "height": 100}, "padding": 10}],
        ["style", 2, {"flexGrow": 1}], ["create", 1, "Box", {"style": 1}], ["create", 2, "Box", {"style": 2}],
        ["insert", 1, 2, 0], ["mount", 1, "hud", null]]));
    u.tick(&Input::default());
    let r = u.core.layout_of(1, 1).unwrap();
    assert_eq!((r[2], r[3]), (300.0, 100.0));
    let c = u.core.layout_of(1, 2).unwrap();
    assert_eq!((c[0] - r[0], c[1] - r[1]), (10.0, 10.0));
    assert_eq!(c[2], 280.0);
}

#[test]
fn rtl_mirrors_a_row_and_its_inline_padding() {
    let mut u = Ui::new();
    u.commit(
        json!([["style", 1, {"size": {"width": 400}, "flexDirection": "row", "padding": {"right": 20}, "direction": "rtl"}],
        ["style", 2, {"size": {"width": 50, "height": 10}}],
        ["create", 1, "Box", {"style": 1}], ["create", 2, "Box", {"style": 2}], ["create", 3, "Box", {"style": 2}],
        ["insert", 1, 2, 0], ["insert", 1, 3, 0], ["mount", 1, "hud", null]]),
    );
    u.tick(&Input::default());
    let root = u.core.layout_of(1, 1).unwrap();
    let first = u.core.layout_of(1, 2).unwrap();
    let second = u.core.layout_of(1, 3).unwrap();
    assert_eq!(first[0] - root[0], 400.0 - 20.0 - 50.0, "the first child at the right, inside the right padding");
    assert!(second[0] < first[0]);
}

fn window(u: &mut Ui) {
    u.commit(json!([["create", 1, "Window", {"title": "W", "onClose": true}],
        ["create", 2, "Pressable", {"onPress": true, "onFocus": true}], ["create", 3, "Pressable", {"onPress": true}],
        ["create", 4, "Slider", {"min": 0, "max": 10, "step": 1, "value": 5, "onChange": true}],
        ["style", 1, {"size": {"height": 60}}], ["set", 2, {"style": 1}], ["set", 3, {"style": 1}],
        ["insert", 1, 2, 0], ["insert", 1, 3, 0], ["insert", 1, 4, 0], ["mount", 1, "window", {"focus": true}]]));
}

#[test]
fn a_window_mounted_with_the_focus_walks_by_the_controller() {
    let mut u = Ui::new();
    window(&mut u);
    u.tick(&Input::default());
    assert_eq!(u.core.focused(), (Some((1, 1)), Some((1, 2))), "its first control");
    assert!(u.core.output().flags & out::FOCUS != 0);
    let evs = u.core.take_events();
    assert!(evs.iter().any(|e| e.node == 2 && e.kind == Ev::Focus));
    u.tick(&Input { nav: navb::DOWN, ..Input::default() });
    assert_eq!(u.core.focused().1, Some((1, 3)));
    u.tick(&Input { nav: navb::CONFIRM, ..Input::default() });
    assert!(u.core.take_events().iter().any(|e| e.node == 3 && e.kind == Ev::Press));
    u.tick(&Input { nav: navb::DOWN, ..Input::default() });
    u.tick(&Input { nav: navb::RIGHT, ..Input::default() });
    let e = u.core.take_events();
    assert!(e.iter().any(|e| e.node == 4 && e.payload == Payload::Number(6.0)), "{e:?}");
    u.tick(&Input { nav: navb::BACK, ..Input::default() });
    assert!(u.core.take_events().iter().any(|e| e.node == 1 && e.kind == Ev::Close));
    assert_eq!(u.core.focused().0, None, "the game has the input back");
}

#[test]
fn a_click_presses_and_a_click_outside_gives_the_input_back() {
    let mut u = Ui::new();
    window(&mut u);
    u.tick(&Input::default());
    let r = u.core.hit((1, 3)).unwrap().rect;
    let p = [(r[0] + r[2]) * 0.5, (r[1] + r[3]) * 0.5];
    u.tick(&Input {
        pointer: p,
        pressed: button::LEFT,
        buttons: button::LEFT,
        flags: flag::POINTER_IN,
        ..Input::default()
    });
    u.tick(&Input { pointer: p, released: button::LEFT, flags: flag::POINTER_IN, ..Input::default() });
    assert!(u.core.take_events().iter().any(|e| e.node == 3 && e.kind == Ev::Press));
    u.tick(&Input { pointer: [5.0, 5.0], pressed: button::LEFT, flags: flag::POINTER_IN, ..Input::default() });
    assert_eq!(u.core.focused().0, None);
}

#[test]
fn a_lists_row_clicked_is_selected_and_pressed() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", null], ["style", 1, {"size": {"height": 200}}],
        ["create", 2, "List", {"count": 3, "itemSize": 40, "style": 1, "onPress": true, "onChange": true}],
        ["insert", 1, 2, 0], ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    u.core.take_events();
    let r = u.core.hit((1, 2)).unwrap().rect;
    let p = [(r[0] + r[2]) * 0.5, r[1] + 60.0]; // (row 1: 40 to 80 px down; at 1080 lines a virtual px is one)
    u.tick(&Input {
        pointer: p,
        pressed: button::LEFT,
        buttons: button::LEFT,
        flags: flag::POINTER_IN,
        ..Input::default()
    });
    u.tick(&Input { pointer: p, released: button::LEFT, flags: flag::POINTER_IN, ..Input::default() });
    let e = u.core.take_events();
    assert!(e.iter().any(|e| e.node == 2 && e.kind == Ev::Change && e.payload == Payload::Number(1.0)), "{e:?}");
    assert!(e.iter().any(|e| e.node == 2 && e.kind == Ev::Press && e.payload == Payload::Number(1.0)), "{e:?}");
}

#[test]
fn a_virtualised_list_asks_for_the_items_that_show() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", null], ["style", 1, {"size": {"height": 400}}],
        ["create", 2, "List", {"count": 10000, "itemSize": 40, "style": 1, "onRange": true, "onChange": true}],
        ["insert", 1, 2, 0], ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    let e = u.core.take_events();
    assert!(e.iter().any(|e| e.node == 2 && e.payload == Payload::Range(0, 14)), "{e:?}");
    u.tick(&Input::default());
    // (the focus is on the list, the window's first control: Down walks its selection past its view, and far enough
    //  that the rows asked for, four to spare each side, no longer start at 0)
    for _ in 0..20 {
        u.tick(&Input { nav: navb::DOWN, ..Input::default() });
    }
    u.tick(&Input::default());
    let e = u.core.take_events();
    assert!(e.iter().any(|e| e.kind == Ev::Change && e.payload == Payload::Number(0.0)), "the first Down: row 0 {e:?}");
    assert!(e.iter().any(|e| e.kind == Ev::Change && e.payload == Payload::Number(19.0)), "{e:?}");
    assert!(e.iter().any(|e| e.kind == Ev::Range && matches!(e.payload, Payload::Range(f, _) if f > 0)), "{e:?}");
}

#[test]
fn a_list_that_grows_changes_and_is_emptied_lays_out_again() {
    // (link-hud's rupee log: a row, then a new one before it, then all gone. Its rows are out of flow, which taffy keeps
    //  in a list of the List's own; laid out with no children the List kept the removed rows there and rounding the
    //  layout read them: "invalid SlotMap key used")
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", null], ["style", 1, {"size": {"height": 200}}],
        ["create", 2, "List", {"count": 1, "itemSize": 40, "style": 1}], ["insert", 1, 2, 0],
        ["create", 10, "Box", null], ["insert", 2, 10, 0], ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    u.commit(json!([["set", 2, {"count": 2}], ["create", 11, "Box", null], ["insert", 2, 11, 10]]));
    u.tick(&Input::default());
    assert_eq!(u.core.layout_of(1, 10).map(|r| r[3]), Some(40.0), "a row is an item high");
    u.commit(json!([["set", 2, {"count": 0}], ["remove", 10], ["remove", 11]]));
    u.tick(&Input::default());
    assert!(u.core.layout_of(1, 10).is_none());
    u.commit(json!([["set", 2, {"count": 1}], ["create", 12, "Box", null], ["insert", 2, 12, 0]]));
    u.tick(&Input::default());
    assert!(u.core.layout_of(1, 12).is_some(), "a row again");
}

#[test]
fn layout_events_say_a_nodes_size_once() {
    let mut u = Ui::new();
    u.commit(
        json!([["style", 1, {"size": {"width": 120, "height": 30}}], ["create", 1, "Box", {"style": 1, "onLayout": true}],
        ["mount", 1, "hud", null]]),
    );
    u.tick(&Input::default());
    let e = u.core.take_events();
    assert_eq!(e.iter().filter(|e| e.kind == Ev::Layout).count(), 1);
    assert!(e.iter().any(|e| e.payload == Payload::Size(120.0, 30.0)));
    u.commit(json!([["set", 1, {"style": 1}]]));
    u.tick(&Input::default());
    assert!(u.core.take_events().is_empty(), "the same size: no event");
}

#[test]
fn a_hud_root_hides_with_the_games_hud_unless_alone() {
    let mut u = Ui::new();
    u.commit(json!([["style", 1, {"size": {"width": 10, "height": 10}, "background": "#ff0000"}],
        ["create", 1, "Box", {"style": 1}], ["create", 2, "Box", {"style": 1}],
        ["mount", 1, "hud", null], ["mount", 2, "hud", {"hideWithGame": false}]]));
    let f = u.tick(&Input::default()).unwrap();
    assert_eq!(f.list.quads.len(), 2);
    u.core.apply(Msg::HudHidden(true));
    let f = u.tick(&Input::default()).unwrap();
    assert_eq!(f.list.quads.len(), 1);
}

#[test]
fn the_screen_is_1080_high_and_wider_on_a_wide_one() {
    let (s, v) = screen_for(3840, 2160);
    assert_eq!((s, v), (2.0, [1920.0, 1080.0]));
    let (s, v) = screen_for(3440, 1440);
    assert!((s - 1440.0 / 1080.0).abs() < 1e-5);
    assert!(v[0] > 1920.0);
}

#[test]
fn a_window_painted_before_its_controls_takes_the_focus_when_the_first_shows() {
    // (the Insert menu's page is "Loading…" for a frame or two: its Tabs, when they come, get the focus)
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", {"title": "W"}], ["create", 2, "Text", {}],
        ["insert", 1, 2, 0], ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    assert_eq!(u.core.output().focus, None, "nothing to focus yet");
    u.commit(json!([["remove", 2], ["create", 3, "Tabs", {"titles": ["Video", "Audio"], "selected": 0}],
        ["insert", 1, 3, 0]]));
    u.tick(&Input::default());
    assert_eq!(u.core.output().focus.as_deref(), Some("Video"), "the first control that shows");
}

#[test]
fn the_focused_controls_name_is_its_label_else_its_tabs_shown_title_else_its_focus_key() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", {"title": "W"}],
        ["create", 2, "Tabs", {"titles": ["Video", "Audio"], "selected": 1}],
        ["insert", 1, 2, 0], ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    let o = u.core.output();
    assert_eq!((o.label.as_deref(), o.focus.as_deref()), (None, Some("Audio")), "a Tabs: no help box title, its tab");
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", {"title": "W"}], ["create", 2, "Pressable", {"focusKey": "@back"}],
        ["insert", 1, 2, 0], ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    let o = u.core.output();
    assert_eq!((o.label.as_deref(), o.focus.as_deref()), (None, Some("@back")));
    let c = o.c();
    assert_eq!(c.nfocus, 5);
}

#[test]
fn a_fields_selection_is_copied_once_and_the_focused_controls_label_and_help_are_said() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", {"title": "W"}],
        ["create", 2, "TextInput", {"value": "hello world", "label": "Name", "help": "Who it is", "onChange": true}],
        ["insert", 1, 2, 0], ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    let o = u.core.output();
    assert_eq!((o.label.as_deref(), o.help.as_deref()), (Some("Name"), Some("Who it is")));
    assert_eq!(o.focus.as_deref(), Some("Name"), "the status's name: its label");
    u.tick(&Input { nav: navb::CONFIRM, ..Input::default() });
    assert!(u.core.output().flags & out::TEXT != 0, "typed into");
    let ctrl = |k: u16| Input { flags: flag::CTRL, keys: vec![k], ..Input::default() };
    u.tick(&ctrl(vk::A));
    u.tick(&ctrl(vk::C));
    let o = u.core.output();
    assert_eq!(o.copy.as_deref(), Some("hello world"));
    assert!(o.c().flags & out::COPY != 0 && o.c().ncopy == 11);
    assert_eq!(u.core.output().copy, None, "said once");
    u.tick(&ctrl(vk::X));
    assert_eq!(u.core.output().copy.as_deref(), Some("hello world"), "cut");
    let evs = u.core.take_events();
    assert!(
        evs.iter().any(|e| e.node == 2 && e.kind == Ev::Change && e.payload == Payload::Text(String::new())),
        "the cut emptied it: {evs:?}"
    );
}

#[test]
fn a_world_root_shows_where_the_main_thread_placed_it_in_a_group_of_its_own() {
    let mut u = Ui::new();
    u.commit(json!([["style", 1, {"size": {"width": 100, "height": 20}}],
        ["create", 1, "World", {"at": {"x": 1, "y": 2, "z": 3}, "occlude": "fade", "style": 1}],
        ["mount", 1, "world", null]]));
    assert!(u.tick(&Input::default()).is_none_or(|f| f.roots.is_empty()), "not placed yet: not shown");
    let place = WorldPlace { fx: 0.5, fy: 0.5, depth: 4.0, alpha: 0.75, metres_px: 0.0, point: [1.0, 2.0, 3.0] };
    u.core.apply(Msg::World { mod_serial: 1, id: 1, place: Some(place) });
    let f = u.tick(&Input::default()).expect("a frame");
    let g = f.roots.first().expect("its group");
    assert_eq!((g.kind, g.occlude, g.alpha), (root::WORLD, u32::from(crate::ops::occlude::FADE), 0.75));
    assert_eq!(g.anchor, [960.0, 540.0]);
    assert_eq!(u.core.layout_of(1, 1).map(|r| [r[0], r[1]]), Some([910.0, 520.0]), "centred above its point");
    u.core.apply(Msg::World { mod_serial: 1, id: 1, place: None });
    assert!(u.tick(&Input::default()).expect("a frame without it").roots.is_empty());
}

#[test]
fn a_slot_is_filled_by_another_mods_root_and_the_focus_walks_into_it() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", {"title": "W"}],
        ["create", 2, "Pressable", {"onPress": true}], ["create", 3, "Slot", {"name": "body"}],
        // (a width of its own: a window is as wide as what it holds, and a slot as wide as its window, so with no width
        //  the filler's control would be laid out 0 wide, never shown to the focus)
        ["style", 1, {"size": {"width": 120, "height": 40}}], ["set", 2, {"style": 1}],
        ["insert", 1, 2, 0], ["insert", 1, 3, 0], ["mount", 1, "window", {"focus": true}]]));
    let hash = format!("{:x}", crate::ops::slot_hash("test", "body"));
    let mut other = Shadow::default();
    // (the filler's page runs down, as a page does: a Box's row would leave its Pressable no width to be reached)
    let b = json!([["style", 1, {"size": {"height": 30}}], ["style", 2, {"flexDirection": "column"}],
        ["create", 5, "Box", {"style": 2}],
        ["create", 6, "Pressable", {"onPress": true, "style": 1}], ["insert", 5, 6, 0],
        ["mount", 5, "slot", {"hash": hash}]]);
    let changes = other.commit(&b, ALL, &|_| Ok(())).unwrap();
    u.core.apply(Msg::Batch { mod_serial: 2, id: Arc::from("other"), name: Arc::from("Other"), changes });
    for _ in 0..3 {
        u.tick(&Input::default());
    }
    assert_eq!(u.core.focused().1, Some((1, 2)));
    u.tick(&Input { nav: navb::DOWN, ..Input::default() });
    assert_eq!(u.core.focused().1, Some((2, 6)), "into the filler's control");
    u.tick(&Input { nav: navb::CONFIRM, ..Input::default() });
    assert!(u.core.take_events().iter().any(|e| e.mod_serial == 2 && e.node == 6 && e.kind == Ev::Press));
    let slot = u.core.layout_of(1, 3).unwrap();
    assert_eq!(slot[3], 30.0, "as tall as what fills it");
}

#[test]
fn the_hosted_page_takes_the_menus_input_and_says_back_it_did_not_take() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Box", null], ["create", 2, "Pressable", {"onPress": true}],
        ["insert", 1, 2, 0], ["mount", 1, "settings", null]]));
    let host =
        Some(Host { rect: [100.0, 100.0, 900.0, 700.0], mod_id: "test".into(), surface: 1, bar: None, fallback: None });
    let menu = |nav| Input { flags: flag::MENU_OPEN | flag::HOSTED, nav, host: host.clone(), ..Input::default() };
    let f = u.tick(&menu(0)).expect("a frame");
    assert!(f.roots.iter().any(|g| g.kind == root::HOSTED));
    assert_eq!(u.core.layout_of(1, 1).map(|r| [r[0], r[1]]), Some([100.0, 100.0]), "laid into its rect");
    u.tick(&menu(0));
    assert_eq!(u.core.focused(), (Some((1, 1)), Some((1, 2))));
    u.tick(&menu(navb::BACK));
    assert!(u.core.output().flags & out::BACK != 0, "no @back control: the menu goes back");
    assert!(u.core.output().flags & out::BACK == 0, "said once");
}

#[test]
fn the_hosted_pages_top_tabs_are_drawn_in_its_hosts_banner_and_clicked_there() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Box", null], ["create", 2, "Tabs", {"titles": ["A", "B"], "onChange": true}],
        ["create", 3, "Pressable", {"onPress": true}], ["insert", 1, 2, 0], ["insert", 2, 3, 0],
        ["mount", 1, "settings", null]]));
    let bar = [0.0, 0.0, 1920.0, 80.0];
    let host =
        |bar| Some(Host { rect: [100.0, 100.0, 900.0, 700.0], mod_id: "test".into(), surface: 1, bar, fallback: None });
    let menu = |bar, pressed, released| Input {
        flags: flag::MENU_OPEN | flag::HOSTED | flag::POINTER_IN,
        pointer: [1100.0, 40.0],
        pressed,
        released,
        host: host(bar),
        ..Input::default()
    };
    u.tick(&menu(None, 0, 0));
    let strip = u.core.layout_of(1, 3).unwrap()[1] - u.core.layout_of(1, 2).unwrap()[1];
    assert!(strip > 0.0, "its own strip of titles without a banner");
    let f = u.tick(&menu(Some(bar), 0, 0)).expect("a frame");
    let g = f.roots.iter().find(|g| g.kind == root::HOSTED_BAR).expect("the titles' group");
    assert_eq!(g.rect, bar);
    assert!(g.count > 0);
    assert_eq!(u.core.layout_of(1, 3).unwrap()[1], u.core.layout_of(1, 2).unwrap()[1], "no strip in the page");
    u.tick(&menu(Some(bar), button::LEFT, 0));
    let evs = u.core.take_events();
    assert!(
        evs.iter().any(|e| e.node == 2 && e.kind == Ev::Change && matches!(e.payload, Payload::Number(v) if v == 1.0)),
        "B, clicked in the banner: {evs:?}"
    );
}

/// The menu's script in a headless run (RX_VK_MENU_SCRIPT: its TABR and TABL, the renderer's ui_host_nav) moves the
/// hosted page's top Tabs drawn in its host's banner, as Q and E do: l8's boot walk stayed on its first tab.
#[test]
fn the_hosted_pages_banner_tabs_move_by_the_tab_keys() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Box", null], ["create", 2, "Tabs", {"titles": ["A", "B"], "onChange": true}],
        ["create", 3, "Pressable", {"onPress": true}], ["insert", 1, 2, 0], ["insert", 2, 3, 0],
        ["mount", 1, "settings", null]]));
    let bar = [0.0, 0.0, 1920.0, 80.0];
    let host = Some(Host {
        rect: [100.0, 100.0, 900.0, 700.0],
        mod_id: "test".into(),
        surface: 1,
        bar: Some(bar),
        fallback: None,
    });
    let menu = |nav| Input { flags: flag::MENU_OPEN | flag::HOSTED, nav, host: host.clone(), ..Input::default() };
    u.tick(&menu(0));
    u.tick(&menu(0));
    u.core.take_events();
    u.tick(&menu(navb::TAB_NEXT));
    let evs = u.core.take_events();
    assert!(
        evs.iter().any(|e| e.node == 2 && e.kind == Ev::Change && matches!(e.payload, Payload::Number(v) if v == 1.0)),
        "B, by the next tab's key: {evs:?}"
    );
}

#[test]
fn a_slider_shows_its_value_and_a_compare_moves_by_the_arrows() {
    let mut p = crate::ops::NodeProps { min: 0.0, max: 2.0, step: 1.0, ..Default::default() };
    p.options = Arc::from([Arc::from("Off"), Arc::from("Low"), Arc::from("High")]);
    assert_eq!(crate::paint::slider_text(&p, 1.0).as_deref(), Some("Low"));
    p.options = Arc::from([]);
    p.unit = Some(Arc::from("%"));
    assert_eq!(crate::paint::slider_text(&p, 50.0).as_deref(), Some("50 %"));
    p.unit = Some(Arc::from("x"));
    p.scale = Some(0.1);
    assert_eq!(crate::paint::slider_text(&p, 40.0).as_deref(), Some("4.0 x"), "times its displayScale, one decimal");
    p.scale = Some(0.01);
    assert_eq!(crate::paint::slider_text(&p, 5.0).as_deref(), Some("0.05 x"));
    assert_eq!(crate::ops::decimals(0.00001), None, "more decimals than a slider writes");
    p.scale = None;
    p.unit = Some(Arc::from("%"));
    let mut u = Ui::new();
    u.commit(
        json!([["create", 1, "Window", {"title": "W"}], ["create", 2, "Compare", {"value": 0.5, "onChange": true}],
        ["create", 3, "Box", null], ["create", 4, "Box", null], ["insert", 2, 3, 0], ["insert", 2, 4, 0],
        ["insert", 1, 2, 0], ["mount", 1, "window", {"focus": true}]]),
    );
    u.tick(&Input::default());
    u.tick(&Input { nav: navb::RIGHT, ..Input::default() });
    let evs = u.core.take_events();
    assert!(
        evs.iter().any(|e| e.node == 2
            && e.kind == Ev::Change
            && matches!(e.payload, Payload::Number(v) if (v - 0.55).abs() < 1e-9)),
        "{evs:?}"
    );
}

#[test]
fn down_on_a_scrolling_page_reaches_the_controls_past_its_view_and_reveals_them() {
    let mut u = Ui::new();
    let mut b = vec![
        json!(["create", 1, "Window", {"title": "W"}]),
        // (rows that keep their height: an empty control has no content to stop flex shrinking it into the view)
        json!(["style", 1, {"size": {"height": 60}, "flexShrink": 0}]),
        json!(["style", 2, {"size": {"height": 130}}]),
        json!(["create", 2, "Scroll", {"style": 2}]),
        json!(["insert", 1, 2, 0]),
    ];
    for i in 0..6 {
        b.push(json!(["create", 10 + i, "Pressable", {"onPress": true, "style": 1}]));
        b.push(json!(["insert", 2, 10 + i, 0]));
    }
    b.push(json!(["mount", 1, "window", {"focus": true}]));
    u.commit(Value::Array(b));
    u.tick(&Input::default());
    assert_eq!(u.core.focused().1, Some((1, 10)));
    let past = u.core.hit((1, 13)).unwrap().visible;
    assert!(past[3] <= past[1], "the fourth row starts wholly past the view");
    for row in 11..16 {
        u.tick(&Input { nav: navb::DOWN, ..Input::default() });
        u.tick(&Input::default());
        assert_eq!(u.core.focused().1, Some((1, row)), "Down reaches row {row}");
        let v = u.core.hit((1, row)).unwrap().visible;
        assert!(v[3] > v[1], "row {row} scrolled into the view");
    }
}

#[test]
fn a_canvas_is_told_the_pointers_moves_over_it_and_its_leaving() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", {"title": "W"}], ["style", 1, {"size": {"width": 200, "height": 100}}],
        ["create", 2, "Canvas", {"style": 1, "onPointer": true}], ["insert", 1, 2, 0],
        ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    u.core.take_events();
    let r = u.core.hit((1, 2)).unwrap().rect;
    let at = |dx: f32| Input { pointer: [r[0] + dx, r[1] + 10.0], flags: flag::POINTER_IN, ..Input::default() };
    let kinds = |u: &mut Ui| -> Vec<&'static str> {
        u.core
            .take_events()
            .into_iter()
            .filter(|e| e.node == 2)
            .filter_map(|e| match e.payload {
                Payload::Pointer(_, _, k) => Some(k),
                _ => None,
            })
            .collect()
    };
    u.tick(&at(10.0));
    assert_eq!(kinds(&mut u), ["move"]);
    u.tick(&at(10.0));
    assert!(kinds(&mut u).is_empty(), "no move while the pointer stays");
    u.tick(&at(30.0));
    assert_eq!(kinds(&mut u), ["move"]);
    u.tick(&Input { released: button::LEFT, ..at(30.0) });
    assert_eq!(kinds(&mut u), ["up"]);
    u.tick(&Input { pointer: [1900.0, 1000.0], flags: flag::POINTER_IN, ..Input::default() });
    assert_eq!(kinds(&mut u), ["leave"]);
    u.tick(&at(30.0));
    assert_eq!(kinds(&mut u), ["move"]);
    u.tick(&Input { pointer: [r[0] + 30.0, r[1] + 10.0], ..Input::default() });
    assert_eq!(kinds(&mut u), ["leave"], "the pointer out of the picture");
}

#[test]
fn a_windows_close_on_action_closes_it_only_while_it_has_the_focus() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", {"title": "W", "onClose": true, "closeOn": "toggle"}],
        ["create", 2, "Pressable", {"onPress": true}], ["insert", 1, 2, 0], ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    assert_eq!(u.core.focused().0, Some((1, 1)));
    u.core.take_events();
    let close_on = |a: &str| Msg::CloseOn { mod_serial: 1, action: Arc::from(a) };
    u.core.apply(close_on("other"));
    u.core.apply(Msg::CloseOn { mod_serial: 2, action: Arc::from("toggle") });
    u.tick(&Input::default());
    assert!(!u.core.take_events().iter().any(|e| e.kind == Ev::Close), "another action, another mod's: no close");
    assert_eq!(u.core.focused().0, Some((1, 1)));
    u.core.apply(close_on("toggle"));
    u.tick(&Input::default());
    assert!(u.core.take_events().iter().any(|e| e.node == 1 && e.kind == Ev::Close));
    assert_eq!(u.core.focused().0, None, "the game has the input back");
}

#[test]
fn the_fallback_page_is_hosted_in_the_mods_place_while_it_has_one() {
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Box", null], ["mount", 1, "settings", null]]));
    let fallback = |b: Value| {
        let mut sh = Shadow::default();
        let changes = sh.commit(&b, ALL, &|_| Ok(())).expect("kept");
        Msg::Batch { mod_serial: 2, id: Arc::from("engine:fb"), name: Arc::from("fb"), changes }
    };
    let host = Some(Host {
        rect: [100.0, 100.0, 900.0, 700.0],
        mod_id: "test".into(),
        surface: 1,
        bar: None,
        fallback: Some("engine:fb".into()),
    });
    let menu = Input { flags: flag::MENU_OPEN | flag::HOSTED, host, ..Input::default() };
    u.tick(&menu);
    assert_eq!(u.core.hosted.map(|h| h.0), Some((1, 1)), "no fallback page: the mod's");
    u.core.apply(fallback(json!([["create", 5, "Box", null], ["mount", 5, "settings", null]])));
    u.tick(&menu);
    assert_eq!(u.core.hosted.map(|h| h.0), Some((2, 5)), "the fallback's, first");
    u.core.apply(fallback(json!([["reset"]])));
    u.tick(&menu);
    assert_eq!(u.core.hosted.map(|h| h.0), Some((1, 1)), "taken down: the mod's again");
}

// ---- animation (crate::anim): stepped by the presents' dt, no batch a frame ----

fn at(dt: f32) -> Input {
    Input { dt, ..Input::default() }
}

fn opacity(u: &Ui, id: u32) -> f32 {
    #[allow(clippy::cast_possible_truncation)]
    let o = u.core.look_of(1, id).expect("laid out")["opacity"].as_f64().unwrap() as f32;
    o
}

#[test]
fn a_transition_eases_a_style_change_painting_again_without_laying_out() {
    let mut u = Ui::new();
    u.commit(json!([
        ["style", 1, {"size": {"width": 100, "height": 40}, "background": "#ffffff",
            "transition": {"opacity": {"duration": 1, "easing": "linear"}}}],
        ["style", 2, {"opacity": 0}],
        ["create", 1, "Box", {"style": [1]}], ["mount", 1, "hud", null]]));
    u.tick(&at(0.0));
    assert_eq!(opacity(&u, 1), 1.0, "first shown: no transition");
    u.commit(json!([["set", 1, {"style": [1, 2]}]]));
    u.tick(&at(0.0));
    let (layouts, paints) = (u.core.work.layouts, u.core.work.paints);
    assert!(u.core.output().flags & out::ANIMATING != 0, "it asks for the next present");
    assert!(u.tick(&at(0.5)).is_some());
    assert!((opacity(&u, 1) - 0.5).abs() < 1e-3, "{}", opacity(&u, 1));
    assert_eq!((u.core.work.layouts, u.core.work.paints), (layouts, paints + 1), "painted again, not laid out");
    u.tick(&at(0.6));
    assert_eq!(opacity(&u, 1), 0.0);
    assert!(u.core.output().flags & out::ANIMATING == 0, "over");
    assert!(u.tick(&at(0.1)).is_none(), "idle again");
}

#[test]
fn a_size_transition_lays_out_each_step() {
    let mut u = Ui::new();
    u.commit(json!([
        ["style", 1, {"size": {"width": 100, "height": 40}, "transition": {"size": {"duration": 1, "easing": "linear"}}}],
        ["style", 2, {"size": {"width": 300}}],
        ["create", 1, "Box", {"style": [1]}], ["mount", 1, "hud", null]]));
    u.tick(&at(0.0));
    u.commit(json!([["set", 1, {"style": [1, 2]}]]));
    u.tick(&at(0.0));
    assert_eq!(u.core.layout_of(1, 1).unwrap()[2], 100.0, "laid out where it eases from");
    u.tick(&at(0.5));
    let w = u.core.layout_of(1, 1).unwrap()[2];
    assert!((w - 200.0).abs() < 1.0, "{w}");
    assert_eq!(u.core.layout_of(1, 1).unwrap()[3], 40.0);
    u.tick(&at(1.0));
    assert_eq!(u.core.layout_of(1, 1).unwrap()[2], 300.0);
}

#[test]
fn an_enter_plays_as_a_root_first_shows_and_an_exit_as_it_goes() {
    let mut u = Ui::new();
    u.commit(json!([
        ["style", 1, {"size": {"width": 100, "height": 40}, "background": "#ffffff",
            "enter": {"opacity": 0, "translate": {"y": -20}, "duration": 1, "easing": "linear"},
            "exit": {"opacity": 0, "scale": 0.5, "duration": 2, "easing": "linear"}}],
        ["create", 1, "Box", {"style": 1}], ["mount", 1, "hud", null]]));
    u.tick(&at(0.0));
    assert_eq!(opacity(&u, 1), 0.0);
    u.tick(&at(0.25));
    let l = u.core.look_of(1, 1).unwrap();
    assert!((opacity(&u, 1) - 0.25).abs() < 1e-3);
    assert!((l["translate"][1].as_f64().unwrap() + 15.0).abs() < 1e-3, "{l}");
    let f = u.tick(&at(0.25)).unwrap();
    let q = f.list.quads[0];
    assert!((q.rect[1] - (32.0 - 10.0)).abs() < 0.01, "moved up by what is left of the enter's move: {:?}", q.rect);
    assert!((q.color[3] - 0.5).abs() < 1e-3);
    u.tick(&at(1.0));
    assert_eq!(opacity(&u, 1), 1.0);
    // (unmounted and removed: gone from the mod's tree at once, its exit drawn from its last list)
    u.commit(json!([["unmount", 1], ["remove", 1]]));
    let f = u.tick(&at(0.0)).unwrap();
    assert_eq!(f.roots.len(), 1, "its exit's group");
    assert!(u.core.tree().as_array().unwrap().is_empty());
    let f = u.tick(&at(1.0)).unwrap();
    let q = f.list.quads[0];
    assert!((q.color[3] - 0.5).abs() < 1e-3, "half faded: {:?}", q.color);
    assert!(((q.rect[2] - q.rect[0]) - 75.0).abs() < 0.01, "scaled about its middle: {:?}", q.rect);
    let l = u.core.look_of(1, 1).expect("a test sees it leave");
    assert_eq!(l["leaving"], true);
    assert!((l["opacity"].as_f64().unwrap() - 0.5).abs() < 1e-3);
    assert!(u.core.output().flags & out::ANIMATING != 0);
    let f = u.tick(&at(1.0)).unwrap();
    assert!(f.roots.is_empty() && f.list.quads.is_empty(), "over");
    assert!(u.core.look_of(1, 1).is_none());
    assert!(u.tick(&at(1.0)).is_none());
}

#[test]
fn a_root_with_no_exit_goes_at_once() {
    let mut u = Ui::new();
    u.commit(json!([["style", 1, {"size": {"width": 10, "height": 10}, "background": "#ffffff"}],
        ["create", 1, "Box", {"style": 1}], ["mount", 1, "hud", null]]));
    u.tick(&at(0.0));
    u.commit(json!([["remove", 1]]));
    assert!(u.tick(&at(0.0)).unwrap().roots.is_empty());
}

#[test]
fn a_mount_for_seconds_plays_its_exit_and_tells_its_mod() {
    let mut u = Ui::new();
    u.commit(json!([
        ["style", 1, {"size": {"width": 100, "height": 40}, "background": "#ffffff",
            "exit": {"opacity": 0, "duration": 1, "easing": "linear"}}],
        ["create", 1, "Box", {"style": 1}], ["mount", 1, "hud", null], ["lifetime", 1, 3]]));
    u.tick(&at(0.0));
    for _ in 0..29 {
        u.tick(&at(0.1));
    }
    assert!(u.core.take_events().is_empty(), "2.9 s: still shown");
    assert_eq!(opacity(&u, 1), 1.0);
    u.tick(&at(0.1));
    let ev = u.core.take_events();
    assert_eq!((ev.len(), ev[0].node, ev[0].kind), (1, 1, Ev::Expire), "its mod hears its time ran out");
    assert_eq!(u.core.tree()[0]["closed"], true, "not shown, though its mod has it till it unmounts it");
    u.tick(&at(0.5));
    assert!((opacity(&u, 1) - 0.5).abs() < 1e-3, "fading");
    // (the reconciler unmounts it: the exit already playing goes on, not again)
    u.commit(json!([["unmount", 1], ["remove", 1]]));
    let f = u.tick(&at(0.0)).unwrap();
    assert_eq!(f.roots.len(), 1);
    u.tick(&at(0.5));
    assert!(u.core.look_of(1, 1).is_none(), "gone at 4 s");
}

#[test]
fn a_lifetime_is_a_mounted_roots() {
    let mut s = Shadow::default();
    let e = s.commit(&json!([["create", 1, "Box", null], ["lifetime", 1, 3]]), ALL, &|_| Ok(())).unwrap_err();
    assert!(e.to_string().contains("not mounted"), "{e}");
}

#[test]
fn translate_and_scale_move_a_node_and_its_children_as_painted() {
    let mut u = Ui::new();
    u.commit(json!([
        ["style", 1, {"size": {"width": 100, "height": 100}, "translate": {"x": 50}, "scale": 2}],
        ["style", 2, {"size": {"width": 10, "height": 10}, "background": "#ffffff"}],
        ["create", 1, "Box", {"style": 1}], ["create", 2, "Box", {"style": 2}], ["insert", 1, 2, 0],
        ["mount", 1, "hud", {"region": "top-left", "margin": 0}]]));
    let f = u.tick(&at(0.0)).unwrap();
    // (the child at 0..10 of the box, scaled 2 about the box's middle (50, 50), then 50 across)
    assert_eq!(f.list.quads[0].rect, [0.0, -50.0, 20.0, -30.0]);
    assert_eq!(u.core.layout_of(1, 2).unwrap()[..2], [0.0, 0.0], "its place in the layout kept");
}

#[test]
fn a_click_on_a_rows_name_focuses_its_control() {
    // (a Field: its label, then its control on the same line. The label is no control: a click on it focuses the
    // control beside it, as an HTML label's does; the Insert menu's rows are Fields)
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", {"title": "W"}],
        ["style", 1, {"flexDirection": "row", "size": {"width": 600, "height": 40}}], ["style", 2, {"size": {"width": 200}}],
        ["create", 2, "Box", {"style": 1}], ["create", 3, "Text", {"style": 2}], ["text", 3, "Sharpness"],
        ["create", 4, "Slider", {"min": 0, "max": 10, "step": 1, "value": 5, "onChange": true, "style": 2}],
        ["create", 5, "Pressable", {"onPress": true, "autoFocus": true}],
        ["insert", 2, 3, 0], ["insert", 2, 4, 0], ["insert", 1, 2, 0], ["insert", 1, 5, 0],
        ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    let field = u.core.hit((1, 4)).unwrap().rect;
    assert_eq!(u.core.focused().1, Some((1, 5)), "its autoFocus control first");
    let p = [field[0] - 100.0, (field[1] + field[3]) * 0.5]; // (on the name, left of the slider)
    u.tick(&Input {
        pointer: p,
        pressed: button::LEFT,
        buttons: button::LEFT,
        flags: flag::POINTER_IN,
        ..Input::default()
    });
    u.tick(&Input { pointer: p, released: button::LEFT, flags: flag::POINTER_IN, ..Input::default() });
    assert_eq!(u.core.focused().1, Some((1, 4)), "the name's control focused");
    assert!(!u.core.take_events().iter().any(|e| e.node == 4 && e.kind == Ev::Change), "focused only, not changed");
}

#[test]
fn a_control_gone_from_an_open_window_gives_the_focus_to_its_autofocus_one() {
    // (the Insert menu's restart question: the page's rows swapped for its two buttons in the same hosted page)
    let mut u = Ui::new();
    window(&mut u);
    u.tick(&Input::default());
    assert_eq!(u.core.focused().1, Some((1, 2)));
    u.commit(json!([["remove", 2], ["remove", 3], ["remove", 4],
        ["create", 6, "Pressable", {"onPress": true}], ["create", 7, "Pressable", {"onPress": true, "autoFocus": true}],
        ["insert", 1, 6, 0], ["insert", 1, 7, 0]]));
    u.tick(&Input::default());
    assert_eq!(u.core.focused().1, Some((1, 7)), "the autoFocus control");
    u.tick(&Input { nav: navb::CONFIRM, ..Input::default() });
    assert!(u.core.take_events().iter().any(|e| e.node == 7 && e.kind == Ev::Press), "Enter presses it");
}

#[test]
fn a_tab_switched_from_a_row_focuses_the_new_pages_first_row() {
    // (the Insert menu: E on a row switches the tab; the row goes with its page, and the focus lands on the new page's
    // first row, not nowhere; on the tab strip it stays there)
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Window", {"title": "W"}],
        ["create", 2, "Tabs", {"titles": ["Video", "Audio"], "selected": 0}],
        ["create", 3, "Pressable", {"onPress": true, "autoFocus": true}],
        ["insert", 1, 2, 0], ["insert", 1, 3, 0], ["mount", 1, "window", {"focus": true}]]));
    u.tick(&Input::default());
    assert_eq!(u.core.focused().1, Some((1, 3)), "a row of Video");
    u.commit(json!([["set", 2, {"selected": 1}], ["remove", 3], ["create", 4, "Pressable", {"onPress": true}],
        ["create", 5, "Pressable", {"onPress": true}], ["insert", 1, 4, 0], ["insert", 1, 5, 0]]));
    u.tick(&Input::default());
    assert_eq!(u.core.focused().1, Some((1, 4)), "Audio's first row");
    u.tick(&Input { nav: navb::UP, ..Input::default() });
    assert_eq!(u.core.focused().1, Some((1, 2)), "up to the strip");
    u.commit(json!([["set", 2, {"selected": 0}], ["remove", 4], ["remove", 5],
        ["create", 6, "Pressable", {"onPress": true}], ["insert", 1, 6, 0]]));
    u.tick(&Input::default());
    assert_eq!(u.core.focused().1, Some((1, 2)), "on the strip: it stays there");
}

#[test]
fn a_trees_going_makes_a_frame_without_it() {
    // (the start-up screen and the menu's frame end with `Msg::Gone`; with nothing else changing, the renderer was
    // given the last frame, theirs still in it, again)
    let mut u = Ui::new();
    u.commit(json!([["create", 1, "Box", null], ["create", 2, "Text", null], ["insert", 1, 2, 0],
        ["text", 2, "Hello"], ["mount", 1, "hud", {"region": "top-left"}]]));
    let idle = Input::default();
    assert!(!u.tick(&idle).expect("the first frame").list.batches.is_empty());
    u.core.apply(Msg::Gone(1));
    let f = u.tick(&idle).expect("a frame for the tree gone");
    assert!(f.list.batches.is_empty(), "nothing of it drawn");
    assert!(u.tick(&idle).is_none(), "then idle");
}

#[test]
fn an_autofocus_list_drawn_after_the_window_opened_takes_the_focus() {
    // (the mod inspector: its window's first controls drawn in one flush, its table, a List with autoFocus, in the next
    // (a render slice cut short); the table takes the focus from the first control, as it would have had it come first)
    let mut u = Ui::new();
    window(&mut u);
    u.tick(&Input::default());
    assert_eq!(u.core.focused().1, Some((1, 2)), "the first control, none asking");
    u.commit(json!([["style", 2, {"size": {"height": 200}}],
        ["create", 9, "List", {"count": 3, "itemSize": 40, "style": 2, "onChange": true, "autoFocus": true}],
        ["insert", 1, 9, 3]]));
    u.tick(&Input::default());
    assert_eq!(u.core.focused().1, Some((1, 9)), "the autoFocus List");
}
