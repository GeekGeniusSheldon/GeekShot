//! UI's spike metrics, game-free (game/DESIGN.md, "The spike's metrics"): `cargo run --release -p game-ui --example
//! ui_metrics [<folder for the pictures>]`. Prints one JSON line a measure:
//!
//! - `idle`: a present with nothing changed (a window of 500 nodes laid out and painted once): its CPU time;
//! - `menu`: a present with one text changed in it (the menu's typical frame), and one whose every style resolves
//!   again (a theme change): their CPU time, and the draw list's size (what the GPU draws a frame);
//! - `cjk_4k`: 2,000 distinct CJK letters in a window at 3840 x 2160: the atlas's pages and CPU bytes, and its upload;
//! - `atlas_repack`: a four-page R8 atlas recovering from pinned pages: the recovery frame's fresh-page upload;
//! - `short_scan`: a HUD changed a present (a text, or its background's colour) beside a CJK window at 3840 x 2160 that
//!   fits in the atlas, and beside one that does not (a list that stays short of letters): the present's CPU time, its
//!   most and its largest upload, the repacks, and an unchanged present's CPU time (skipped, and said so, when no
//!   system font has the ideographs);
//! - `nav`: the controller's Down and Right over a 20 x 10 grid of controls: a step's CPU time;
//! - `pause_grid`: a stationary pointer over the same grid on a registered pause page;
//! - `scroll`: a settings page of 120 rows (a card each, a label and a value) scrolled by the wheel, a notch a present,
//!   then its glide: each present's CPU time (median, p99, most) and the layouts and paints it took;
//! - `hover`: the pointer moved over that page's rows, one row a present: the same;
//! - `nav_scroll`: the keys' Down through its rows, the focus eased into view: the same;
//! - `tab_switch`: three such pages in Tabs, the shown one switched: a switch's first present and the next;
//! - `open_window`: a window of 300 rows mounted (its first present), unmounted, and mounted again (the reopening's);
//! - `pictures`: CJK and Arabic lines drawn by the reference renderer into `<folder>/ui_cjk_arabic.png`.
//!
//! The system's fonts are read for CJK and Arabic (Noto CJK, Noto Sans Arabic, or Windows' own): with none, their
//! letters fall back and the line says so.

use std::sync::Arc;
use std::time::Instant;

use game_ui::core::{Core, Host, Msg};
use game_ui::input::{Input, flag, nav};
use game_ui::shadow::{Grants, Shadow};
use serde_json::{Value, json};

const ALL: Grants = Grants { hud: true, window: true, settings: true, world: true, pause: true };

struct Ui {
    core: Core,
    shadow: Shadow,
    size: (u32, u32),
}

impl Ui {
    fn new(w: u32, h: u32) -> Self {
        Self { core: Core::new(), shadow: Shadow::default(), size: (w, h) }
    }

    fn commit(&mut self, b: &Value) {
        let changes = self.shadow.commit(b, ALL, &|_| Ok(())).expect("a batch the main thread keeps");
        self.core.apply(Msg::Batch { mod_serial: 1, id: Arc::from("metrics"), name: Arc::from("Metrics"), changes });
    }

    fn tick(&mut self, i: &Input) -> Option<game_ui::draw::Frame> {
        self.core.tick(i, self.size.0, self.size.1)
    }
}

/// Microseconds a call of `f`, the median of `n`.
fn time(n: usize, mut f: impl FnMut()) -> f64 {
    let mut v: Vec<f64> = (0..n)
        .map(|_| {
            let t = Instant::now();
            f();
            t.elapsed().as_secs_f64() * 1e6
        })
        .collect();
    v.sort_by(f64::total_cmp);
    v[v.len() / 2]
}

/// A window of `rows` rows of a label and a value each (about 2.5 nodes a row), as the menu's page.
fn menu_window(rows: u32) -> Value {
    let mut ops = vec![
        json!(["style", 1, {"flexDirection": "row", "gap": 12, "size": {"height": 44}, "padding": {"left": 12, "right": 12},
            "alignItems": "center", "hover": {"background": "$selected"}, "focus": {"borderColor": "$focus"}, "border": 2}]),
        json!(["style", 2, {"flexGrow": 1, "color": "$ink"}]),
        json!(["style", 3, {"color": "$accent", "size": {"width": 120}, "textAlign": "end"}]),
        json!(["create", 1, "Window", {"title": "Metrics"}]),
    ];
    let mut id = 2;
    for r in 0..rows {
        let (row, a, b, ta, tb) = (id, id + 1, id + 2, id + 3, id + 4);
        id += 5;
        ops.push(json!(["create", row, "Pressable", {"style": 1, "onPress": true}]));
        ops.push(json!(["create", a, "Box", {"style": 2}]));
        ops.push(json!(["create", b, "Box", {"style": 3}]));
        ops.push(json!(["create", ta, "Text", null]));
        ops.push(json!(["text", ta, format!("Setting number {r}")]));
        ops.push(json!(["create", tb, "Text", null]));
        ops.push(json!(["text", tb, format!("{}", r * 7)]));
        ops.push(json!(["insert", a, ta, 0]));
        ops.push(json!(["insert", b, tb, 0]));
        ops.push(json!(["insert", row, a, 0]));
        ops.push(json!(["insert", row, b, 0]));
        ops.push(json!(["insert", 1, row, 0]));
    }
    ops.push(json!(["mount", 1, "window", {"focus": true}]));
    Value::Array(ops)
}

fn idle_and_menu() {
    let mut u = Ui::new(1920, 1080);
    u.commit(&menu_window(100));
    let idle = Input { dt: 1.0 / 60.0, ..Input::default() };
    let first = Instant::now();
    let f = u.tick(&idle).expect("a first frame");
    let first_us = first.elapsed().as_secs_f64() * 1e6;
    for _ in 0..10 {
        u.tick(&idle);
    }
    let idle_us = time(10_000, || {
        u.tick(&idle);
    });
    println!(
        "{}",
        json!({"measure": "idle", "nodes": u.shadow.len(), "first_frame_us": first_us, "idle_present_us": idle_us,
            "quads": f.list.quads.len(), "batches": f.list.batches.len(), "clips": f.list.clips.len(),
            "vertices": f.list.vertices.len()})
    );
    // (one text changed a present: the root laid out and painted again)
    let mut n = 0u32;
    let one_text = time(300, || {
        n += 1;
        u.commit(&json!([["text", 5, format!("Setting number {n}")]]));
        u.tick(&idle);
    });
    let mut t = 0;
    let theme = time(50, || {
        t = 1 - t;
        u.core.apply(Msg::Theme(t));
        u.tick(&idle);
    });
    let f = u.tick(&Input { nav: nav::DOWN, ..idle.clone() }).unwrap_or_default();
    println!(
        "{}",
        json!({"measure": "menu", "one_text_present_us": one_text, "theme_change_present_us": theme,
            "layouts": u.core.work.layouts, "paints": u.core.work.paints,
            "draw_list_bytes": f.list.quads.len() * 96 + f.list.vertices.len() * 24 + f.list.indices.len() * 4
                + f.list.clips.len() * 48 + f.list.batches.len() * 20})
    );
}

/// `lines` lines of 40 distinct letters of the CJK Unified Ideographs each, in a window filling the screen.
fn cjk_window(lines: u32) -> Value {
    let mut ops = vec![
        json!(["create", 1, "Window", {"title": "CJK", "width": 1800}]),
        json!(["style", 1, {"fontSize": "$text.body"}]),
    ];
    for (id, line) in (2..).zip(0..lines) {
        let text: String = (0..40u32).filter_map(|k| char::from_u32(0x4E00 + line * 40 + k)).collect();
        ops.push(json!(["create", id, "Text", {"style": 1}]));
        ops.push(json!(["text", id, text]));
        ops.push(json!(["insert", 1, id, 0]));
    }
    ops.push(json!(["mount", 1, "window", null]));
    Value::Array(ops)
}

fn cjk_4k() {
    let mut u = Ui::new(3840, 2160);
    u.commit(&cjk_window(50));
    let t = Instant::now();
    let f = u.tick(&Input::default()).expect("a frame");
    let us = t.elapsed().as_secs_f64() * 1e6;
    let upload: usize = f.pages.iter().map(|p| p.pixels.len()).sum();
    let s = u.core.atlas().stats();
    println!(
        "{}",
        json!({"measure": "cjk_4k", "first_frame_us": us, "atlas_bytes": u.core.atlas().bytes(), "pages": s.pages,
            "glyphs": s.glyphs, "skipped": s.skipped, "evictions": s.evictions, "first_upload_bytes": upload,
            "fonts": u.core.fonts().families()})
    );
}

fn atlas_repack() {
    let mut u = Ui::new(11520, 6480);
    // (at 6x, six of these slightly different sizes of A fit per page, three to a shelf, when drawn tallest first: the
    //  larger `i`, the smaller the A; a shelf takes no glyph taller than itself)
    let draw = |sizes: Vec<u32>| {
        let commands: Vec<_> = sizes
            .into_iter()
            .map(|i| json!(["text", 0, 0, "A", "ink", 89.0 + (44.0 - f64::from(i)) / 16.0, "start", false, null]))
            .collect();
        json!(["draw", 1, commands])
    };
    u.commit(&json!([["style", 1, {"size": {"width": 100, "height": 120}}],
        ["create", 1, "Canvas", {"style": 1}], ["mount", 1, "hud", null], draw((0..24).collect())]));
    let idle = Input::default();
    u.tick(&idle).expect("the atlas fills");
    // (draw one glyph from each page before asking for twenty new sizes, pinning all the old pages)
    u.commit(&json!([draw([0, 6, 12, 18].into_iter().chain(24..44).collect())]));
    u.tick(&idle).expect("the frame with capacity misses");
    let before = u.core.atlas().stats();
    let t = Instant::now();
    let recovered = u.tick(&idle).expect("the recovery frame");
    let us = t.elapsed().as_secs_f64() * 1e6;
    let after = u.core.atlas().stats();
    assert!(after.repacks > before.repacks, "the recovery frame repacked the atlas");
    assert_eq!(after.skipped, before.skipped, "all the new sizes fit after the repack");
    let fresh_pages = recovered.pages.iter().filter(|p| p.fresh).count();
    assert_eq!(fresh_pages, game_ui::atlas::R8_PAGES, "the recovery frame replaced all four pages");
    let fresh_upload: usize = recovered.pages.iter().filter(|p| p.fresh).map(|p| p.pixels.len()).sum();
    println!(
        "{}",
        json!({"measure": "atlas_repack", "frame": recovered.serial, "repacks": after.repacks,
            "recovery_frame_us": us, "fresh_pages": fresh_pages, "fresh_upload_bytes": fresh_upload})
    );
}

/// A HUD of 40 short lines beside a CJK window of `lines` lines at 3840 x 2160, the HUD changed a present: one of its
/// texts (`text`; the glyphs it drew before are drawn no more), else its background's colour. The present's CPU time
/// (median and most of 300) and its largest page upload, an unchanged present's (median of 1,000), the letters skipped,
/// the frame's quads, and the repacks in each stage.
fn hud_beside_cjk(lines: u32, text: bool) -> Value {
    let mut u = Ui::new(3840, 2160);
    let mut hud = vec![
        json!(["style", 7, {"background": "$surface"}]),
        json!(["style", 8, {"background": "$accent"}]),
        json!(["create", 100, "Box", {"style": 7}]),
    ];
    for r in 0..40u32 {
        hud.push(json!(["create", 101 + r, "Text", null]));
        hud.push(json!(["text", 101 + r, format!("Setting number {r}")]));
        hud.push(json!(["insert", 100, 101 + r, 0]));
    }
    hud.push(json!(["mount", 100, "hud", null]));
    u.commit(&Value::Array(hud));
    u.tick(&Input::default()).expect("the HUD's frame");
    u.commit(&cjk_window(lines));
    u.tick(&Input::default()).expect("the window's frame");
    let skipped = u.core.atlas().stats().skipped;
    let window_repacks = u.core.atlas().stats().repacks;
    let (mut quads, mut upload_max) = (0, 0);
    let mut v: Vec<f64> = (1..=300u32)
        .map(|n| {
            let t = Instant::now();
            if text {
                u.commit(&json!([["text", 101, format!("Setting number {n}")]]));
            } else {
                u.commit(&json!([["set", 100, {"style": 7 + n % 2}]]));
            }
            let f = u.tick(&Input::default());
            let us = t.elapsed().as_secs_f64() * 1e6;
            if let Some(f) = f {
                quads = f.list.quads.len();
                upload_max = upload_max.max(f.pages.iter().map(|p| p.pixels.len()).sum::<usize>());
            }
            us
        })
        .collect();
    v.sort_by(f64::total_cmp);
    let change_repacks = u.core.atlas().stats().repacks - window_repacks;
    let idle = time(1000, || {
        u.tick(&Input::default());
    });
    let idle_repacks = u.core.atlas().stats().repacks - window_repacks - change_repacks;
    json!({"lines": lines, "change": if text { "text" } else { "colour" }, "skipped": skipped, "quads": quads,
        "change_present_us": v[v.len() / 2], "change_present_max_us": v[v.len() - 1], "upload_max_bytes": upload_max,
        "idle_present_us": idle,
        "repacks": {"window": window_repacks, "changes": change_repacks, "idle": idle_repacks}})
}

fn short_scan() {
    // (30 lines fit in the atlas beside the HUD; 50 do not: the window's list stays short, and each frame another
    //  change makes passes over the frame's quads)
    let fits = hud_beside_cjk(30, true);
    let short = hud_beside_cjk(50, true);
    if fits["skipped"] != 0 || short["skipped"] == 0 {
        // (no system font with the ideographs: each one the same missing-glyph shape, and 50 lines fit too)
        println!(
            "{}",
            json!({"measure": "short_scan", "skipped": "the ideographs are not distinct glyphs (no CJK system font)",
                "fits_skipped": fits["skipped"], "short_skipped": short["skipped"]})
        );
        return;
    }
    let fits_colour = hud_beside_cjk(30, false);
    let short_colour = hud_beside_cjk(50, false);
    println!(
        "{}",
        json!({"measure": "short_scan", "fits": fits, "short": short, "fits_colour": fits_colour,
            "short_colour": short_colour})
    );
}

fn grid(pause: bool) -> Ui {
    let mut u = Ui::new(1920, 1080);
    let mut ops = vec![
        json!(["style", 1, {"flexDirection": "row", "flexWrap": "wrap", "gap": 8, "size": {"width": 1400}}]),
        json!(["style", 2, {"size": {"width": 60, "height": 40}, "focus": {"background": "$accent"}}]),
        if pause {
            json!(["create", 1, "Box", null])
        } else {
            json!(["create", 1, "Window", {"title": "Grid", "width": 1460}])
        },
        json!(["create", 2, "Box", {"style": 1}]),
        json!(["insert", 1, 2, 0]),
    ];
    for k in 0..200u32 {
        ops.push(json!(["create", 10 + k, "Pressable", {"style": 2}]));
        ops.push(json!(["insert", 2, 10 + k, 0]));
    }
    ops.push(if pause {
        json!(["mount", 1, "pause", {"id": "grid"}])
    } else {
        json!(["mount", 1, "window", {"focus": true}])
    });
    u.commit(&Value::Array(ops));
    u
}

fn nav_grid() {
    let mut u = grid(false);
    u.tick(&Input::default());
    u.tick(&Input::default());
    let mut d = 0;
    let step = time(1000, || {
        d += 1;
        let dir = if d % 3 == 0 { nav::RIGHT } else { nav::DOWN };
        u.tick(&Input { nav: dir, ..Input::default() });
    });
    println!("{}", json!({"measure": "nav", "controls": 200, "step_present_us": step, "focused": u.core.focused().1}));
}

fn pause_grid() {
    let mut u = grid(true);
    let mut input = Input {
        flags: flag::HOSTED | flag::POINTER_IN,
        host: Some(Host { rect: [120.0, 110.0, 1800.0, 970.0], ..Host::pause("metrics".into(), "grid", Some(1)) }),
        dt: 1.0 / 60.0,
        ..Input::default()
    };
    u.tick(&input);
    let target = (1, 209);
    input.pointer = u.core.middle_of(target).expect("the last cell of the grid");
    for _ in 0..10 {
        u.tick(&input);
    }
    assert_eq!(u.core.hovered(), Some(target));
    let idle = time(1000, || {
        u.tick(&input);
    });
    println!("{}", json!({"measure": "pause_grid", "controls": 200, "idle_present_us": idle}));
}

fn pictures(dir: &str) {
    let mut u = Ui::new(1280, 400);
    u.commit(&json!([
        ["style", 1, {"padding": 24, "gap": 12, "background": "$surface", "borderRadius": 12, "size": {"width": 1200}}],
        ["style", 2, {"direction": "rtl", "fontSize": "$text.title"}],
        ["style", 3, {"fontSize": "$text.title"}],
        ["create", 1, "Box", {"style": 1}],
        ["create", 2, "Text", {"style": 3}], ["text", 2, "コキリの森 · 海拉鲁 · 하이랄"],
        ["create", 3, "Text", {"style": 2}], ["text", 3, "غابة كوكيري — مرحبا بك في هايرول"],
        ["create", 4, "Text", {"style": 3}], ["text", 4, "Kokiri Forest, Hyrule Field"],
        ["insert", 1, 2, 0], ["insert", 1, 3, 0], ["insert", 1, 4, 0],
        ["mount", 1, "hud", null]
    ]));
    let f = u.tick(&Input::default()).expect("a frame");
    let mut tex = game_ui::reference::Textures::default();
    tex.take(&f);
    let pic = game_ui::reference::render(&f, &tex);
    let path = std::path::Path::new(dir).join("ui_cjk_arabic.png");
    let ok = std::fs::write(&path, pic.png()).is_ok();
    println!(
        "{}",
        json!({"measure": "pictures", "path": path.to_string_lossy(), "written": ok,
        "fonts": u.core.fonts().families(), "glyphs": u.core.atlas().stats().glyphs})
    );
}

/// Microseconds of each present `f` made, `n` of them, with the layouts and paints they took: (median, p99, most).
fn spread(u: &mut Ui, n: usize, mut f: impl FnMut(&mut Ui, usize)) -> Value {
    let (l0, p0) = (u.core.work.layouts, u.core.work.paints);
    let mut v: Vec<f64> = (0..n)
        .map(|i| {
            let t = Instant::now();
            f(u, i);
            t.elapsed().as_secs_f64() * 1e6
        })
        .collect();
    v.sort_by(f64::total_cmp);
    let at = |q: f64| v[((v.len() - 1) as f64 * q).round() as usize];
    json!({"median_us": at(0.5), "p99_us": at(0.99), "most_us": at(1.0), "presents": n,
        "layouts": u.core.work.layouts - l0, "paints": u.core.work.paints - p0})
}

/// A settings page as the menu's is: `rows` rows of a label and a value, each its own card with a border and a hover
/// and focus look, down a Scroll filling a window of 1200 x 860; node ids from `base`.
fn page_ops(base: u32, rows: u32, ops: &mut Vec<Value>) -> u32 {
    let scroll = base;
    ops.push(json!(["create", scroll, "Scroll", {"style": 13}]));
    let mut id = base + 1;
    for r in 0..rows {
        let (row, ta, tb) = (id, id + 1, id + 2);
        id += 3;
        ops.push(json!(["create", row, "Pressable", {"style": 10, "onPress": true, "label": format!("Row {r}")}]));
        ops.push(json!(["create", ta, "Text", {"style": 11}]));
        ops.push(json!(["text", ta, format!("Setting number {r} of the page")]));
        ops.push(json!(["create", tb, "Text", {"style": 12}]));
        ops.push(json!(["text", tb, format!("{}%", r * 7 % 100)]));
        ops.push(json!(["insert", row, ta, 0]));
        ops.push(json!(["insert", row, tb, 0]));
        ops.push(json!(["insert", scroll, row, 0]));
    }
    scroll
}

fn page_styles() -> Vec<Value> {
    vec![
        json!(["style", 10, {"flexDirection": "row", "gap": 12, "size": {"height": 52}, "flexShrink": 0,
            "padding": {"left": 16, "right": 16}, "alignItems": "center", "background": "$surface", "borderRadius": 8,
            "border": 1, "borderColor": "$border", "hover": {"background": "$selected"},
            "focus": {"borderColor": "$focus", "border": 2}}]),
        json!(["style", 11, {"flexGrow": 1, "color": "$ink"}]),
        json!(["style", 12, {"color": "$accent", "size": {"width": 120}, "textAlign": "end"}]),
        json!(["style", 13, {"flexGrow": 1, "gap": 6}]),
    ]
}

/// A window of 1200 x 860 holding one settings page of `rows` rows, focused, mounted.
fn page_window(rows: u32) -> Ui {
    let mut u = Ui::new(1920, 1080);
    let mut ops = page_styles();
    ops.push(json!(["create", 1, "Window", {"title": "Page", "width": 1200, "height": 860}]));
    let scroll = page_ops(2, rows, &mut ops);
    ops.push(json!(["insert", 1, scroll, 0]));
    ops.push(json!(["mount", 1, "window", {"focus": true}]));
    u.commit(&Value::Array(ops));
    let idle = Input { dt: 1.0 / 60.0, ..Input::default() };
    for _ in 0..5 {
        u.tick(&idle);
    }
    u
}

fn scroll_page() {
    let mut u = page_window(120);
    let over = u.core.middle_of((1, 2)).expect("the scroll laid out");
    let notch = |at: [f32; 2]| Input {
        dt: 1.0 / 60.0,
        pointer: at,
        wheel: [0.0, -1.0],
        flags: flag::POINTER_IN,
        ..Input::default()
    };
    let still = Input { dt: 1.0 / 60.0, pointer: over, flags: flag::POINTER_IN, ..Input::default() };
    let turned = notch(over);
    let wheel = spread(&mut u, 90, |u, i| {
        u.tick(if i % 2 == 0 { &turned } else { &still });
    });
    let glide = spread(&mut u, 60, |u, _| {
        u.tick(&still);
    });
    let f = u.tick(&notch(over)).unwrap_or_default();
    println!(
        "{}",
        json!({"measure": "scroll", "rows": 120, "wheel": wheel, "glide": glide, "scrolled": u.core.scroll_of((1, 2)).1,
            "quads": f.list.quads.len(), "batches": f.list.batches.len()})
    );
}

fn hover_page() {
    let mut u = page_window(120);
    let rows: Vec<[f32; 2]> = (0..14).filter_map(|r| u.core.middle_of((1, 3 + 3 * r))).collect();
    let hover = spread(&mut u, 140, |u, i| {
        u.tick(&Input { dt: 1.0 / 60.0, pointer: rows[i % rows.len()], flags: flag::POINTER_IN, ..Input::default() });
    });
    println!("{}", json!({"measure": "hover", "rows": 120, "move": hover}));
}

fn nav_scroll_page() {
    let mut u = page_window(120);
    let down = spread(&mut u, 100, |u, i| {
        let nav = if i % 4 == 0 { nav::DOWN } else { 0 };
        u.tick(&Input { dt: 1.0 / 60.0, nav, ..Input::default() });
    });
    println!("{}", json!({"measure": "nav_scroll", "rows": 120, "down": down, "focused": u.core.focused().1}));
}

fn tab_switch() {
    let mut u = Ui::new(1920, 1080);
    let mut ops = page_styles();
    ops.push(json!(["create", 1, "Window", {"title": "Tabs", "width": 1200, "height": 860}]));
    ops.push(json!(["create", 2, "Tabs", {"titles": ["One", "Two", "Three"], "selected": 0, "onChange": true}]));
    ops.push(json!(["insert", 1, 2, 0]));
    for t in 0..3u32 {
        let scroll = page_ops(1000 * (t + 1), 120, &mut ops);
        ops.push(json!(["insert", 2, scroll, 0]));
    }
    ops.push(json!(["mount", 1, "window", {"focus": true}]));
    u.commit(&Value::Array(ops));
    let idle = Input { dt: 1.0 / 60.0, ..Input::default() };
    for _ in 0..5 {
        u.tick(&idle);
    }
    let mut first = Vec::new();
    let mut next = Vec::new();
    let (l0, p0) = (u.core.work.layouts, u.core.work.paints);
    for s in 1..=30u32 {
        u.commit(&json!([["set", 2, {"titles": ["One", "Two", "Three"], "selected": s % 3, "onChange": true}]]));
        let t = Instant::now();
        u.tick(&idle);
        first.push(t.elapsed().as_secs_f64() * 1e6);
        let t = Instant::now();
        u.tick(&idle);
        next.push(t.elapsed().as_secs_f64() * 1e6);
    }
    first.sort_by(f64::total_cmp);
    next.sort_by(f64::total_cmp);
    println!(
        "{}",
        json!({"measure": "tab_switch", "rows_a_tab": 120, "first_present_median_us": first[first.len() / 2],
            "first_present_most_us": first[first.len() - 1], "next_present_median_us": next[next.len() / 2],
            "layouts": u.core.work.layouts - l0, "paints": u.core.work.paints - p0})
    );
}

fn open_window() {
    let mut u = Ui::new(1920, 1080);
    let mut ops = page_styles();
    ops.push(json!(["create", 1, "Window", {"title": "Big", "width": 1200, "height": 860}]));
    let scroll = page_ops(2, 300, &mut ops);
    ops.push(json!(["insert", 1, scroll, 0]));
    u.commit(&Value::Array(ops));
    let idle = Input { dt: 1.0 / 60.0, ..Input::default() };
    u.tick(&idle);
    let mut opens = Vec::new();
    let mut reopens = Vec::new();
    for n in 0..10 {
        u.commit(&json!([["mount", 1, "window", {"focus": true}]]));
        let t = Instant::now();
        u.tick(&idle);
        let us = t.elapsed().as_secs_f64() * 1e6;
        if n == 0 {
            opens.push(us)
        } else {
            reopens.push(us)
        }
        for _ in 0..3 {
            u.tick(&idle);
        }
        u.commit(&json!([["unmount", 1]]));
        for _ in 0..30 {
            u.tick(&idle); // (its exit, if any, played out)
        }
    }
    reopens.sort_by(f64::total_cmp);
    println!(
        "{}",
        json!({"measure": "open_window", "rows": 300, "first_open_us": opens[0],
            "reopen_median_us": reopens[reopens.len() / 2], "reopen_most_us": reopens[reopens.len() - 1]})
    );
}

fn main() {
    let dir = std::env::args().nth(1).unwrap_or_else(|| ".".into());
    idle_and_menu();
    scroll_page();
    hover_page();
    nav_scroll_page();
    tab_switch();
    open_window();
    if std::env::var_os("UI_METRICS_NEW_ONLY").is_some() {
        return;
    }
    nav_grid();
    pause_grid();
    cjk_4k();
    atlas_repack();
    short_scan();
    pictures(&dir);
}
