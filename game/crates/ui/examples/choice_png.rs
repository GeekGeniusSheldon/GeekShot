//! The inputs (Choice, Slider, Keybind, TextInput) drawn by the reference renderer in each theme, with the pointer
//! over the first and with the keys' focus on it, to compare their look without a game: `cargo run -p game-ui
//! --example choice_png -- <dir> [bare]`. They have the kit's look (`modapi/ui/kit.tsx`'s styles, copied here);
//! `bare` draws the engine's inputs with no children (the look a version whose engine drew them gives them).

use std::sync::Arc;

use game_ui::core::{Core, Msg};
use game_ui::input::{Input, flag, nav};
use game_ui::shadow::{Grants, Shadow};
use serde_json::{Value, json};

const ALL: Grants = Grants { hud: true, window: true, settings: true, world: true, pause: true };
const W: u32 = 960;
const H: u32 = 1080;

fn kit_styles() -> Value {
    json!([
        ["style", 10, {"flexDirection": "row", "alignItems": "center", "size": {"width": "100%"},
            "minSize": {"width": 0, "height": "$row"}, "background": "$surfaceSunken", "border": 2,
            "borderColor": "$border", "borderRadius": "$radius", "color": "$ink",
            "hover": {"borderColor": "$focus"}, "focus": {"borderColor": "$focus"}, "disabled": {"opacity": 0.45}}],
        ["style", 9, {"flexDirection": "row", "alignItems": "center", "size": {"width": "100%"},
            "minSize": {"width": 0, "height": "$row"}, "color": "$ink", "disabled": {"opacity": 0.45}}],
        ["style", 8, {"background": "$surfaceSunken", "borderRadius": "$radius"}],
        ["style", 30, {"gap": "$space.5", "padding": {"left": 24, "right": 24}}],
        ["style", 31, {"flexGrow": 7, "flexBasis": 0, "flexDirection": "row", "alignItems": "center",
            "size": {"height": 12}, "background": "$border", "borderRadius": 6}],
        ["style", 32, {"flexDirection": "row", "alignItems": "center", "justifyContent": "end", "flexShrink": 0,
            "size": {"height": "100%"}, "background": "$accent", "borderRadius": 6}],
        ["style", 33, {"alignItems": "center", "justifyContent": "center", "flexShrink": 0,
            "size": {"width": 0, "height": 0}}],
        ["style", 34, {"flexShrink": 0, "size": {"width": 26, "height": 26}, "borderRadius": 13, "background": "$accent"}],
        ["style", 35, {"flexShrink": 1, "flexBasis": 128, "maxSize": {"width": "42%"}, "minSize": {"width": 0}, "textAlign": "end", "textWrapMode": "noWrap"}],
        ["style", 36, {"justifyContent": "center"}],
        ["style", 37, {"fontWeight": "bold", "textWrapMode": "noWrap", "selected": {"display": "none"}}],
        ["style", 38, {"display": "none", "fontWeight": "bold", "color": "$accent", "textWrapMode": "noWrap",
            "selected": {"display": "flex"}}],
        ["style", 11, {"alignSelf": "stretch", "alignItems": "center", "justifyContent": "center", "flexShrink": 0,
            "size": {"width": "$row"}, "maxSize": {"width": "25%"}}],
        ["style", 13, {"color": "$sand", "fontSize": "$icon"}],
        ["style", 16, {"flexGrow": 1, "flexShrink": 1, "minSize": {"width": 0}, "textWrapMode": "noWrap",
            "textAlign": "center"}],
    ])
}

fn scene(bare: bool) -> Value {
    let mut ops = if bare { vec![] } else { kit_styles().as_array().cloned().unwrap_or_default() };
    ops.push(json!(["style", 1, {"flexDirection": "column", "gap": 16, "padding": 24, "size": {"width": 600}}]));
    ops.push(json!(["style", 2, {"size": {"width": 552, "height": 60}}]));
    ops.push(json!(["create", 1, "Window", {"title": "Choice"}]));
    ops.push(json!(["create", 2, "Box", {"style": 1}]));
    ops.push(json!(["insert", 1, 2, 0]));
    let rows = [
        (json!(["Low", "Medium", "High"]), 1, false),
        (json!(["A very long option, longer than its Choice is wide, that is cut at its end"]), 0, false),
        (json!(["Off", "On"]), 1, true),
    ];
    let mut id = 10;
    for (options, value, disabled) in rows {
        id += 10;
        let text = options[value].as_str().unwrap_or("").to_owned();
        if bare {
            ops.push(
                json!(["create", id, "Choice", {"style": 2, "options": options, "value": value, "disabled": disabled,
                "onChange": true}]),
            );
            ops.push(json!(["insert", 2, id, 0]));
            continue;
        }
        ops.push(json!(["create", id, "Choice", {"style": 9, "options": options, "value": value,
            "disabled": disabled, "onChange": true}]));
        ops.push(json!(["create", id + 6, "Box", {"style": 8, "focusRow": true}]));
        ops.push(json!(["insert", 2, id + 6, 0]));
        ops.push(json!(["insert", id + 6, id, 0]));
        ops.push(json!(["create", id + 1, "Box", {"style": 11, "part": "step"}]));
        ops.push(json!(["create", id + 2, "Icon", {"name": "chevron-left", "style": 13}]));
        ops.push(json!(["create", id + 3, "Text", {"style": 16, "part": "value", "maxLines": 1}]));
        ops.push(json!(["text", id + 3, text]));
        ops.push(json!(["create", id + 4, "Box", {"style": 11, "part": "step"}]));
        ops.push(json!(["create", id + 5, "Icon", {"name": "chevron-right", "style": 13}]));
        for (p, c) in [(id, id + 1), (id + 1, id + 2), (id, id + 3), (id, id + 4), (id + 4, id + 5)] {
            ops.push(json!(["insert", p, c, 0]));
        }
    }
    // (a Slider, a Keybind and a TextInput, and each disabled)
    for (n, disabled) in [(0, false), (1, true)] {
        let base = 200 + n * 50;
        let common = json!({"disabled": disabled, "onChange": true});
        let with = |mut v: Value, more: Value| {
            if let (Some(o), Some(m)) = (v.as_object_mut(), more.as_object()) {
                o.extend(m.clone());
            }
            v
        };
        let style = |kit: Value| if bare { json!(2) } else { kit };
        ops.push(json!([
            "create",
            base,
            "Slider",
            with(
                with(common.clone(), json!({"style": style(json!([9, 30]))})),
                json!({"min": 0, "max": 100, "step": 5, "unit": "%", "value": 30})
            )
        ]));
        if bare {
            ops.push(json!(["insert", 2, base, 0]));
        } else {
            ops.push(json!(["create", base + 6, "Box", {"style": 8, "focusRow": true}]));
            ops.push(json!(["insert", 2, base + 6, 0]));
            ops.push(json!(["insert", base + 6, base, 0]));
            ops.push(json!(["create", base + 1, "Box", {"style": 31, "part": "track"}]));
            ops.push(json!(["create", base + 2, "Box", {"style": 32, "part": "fill"}]));
            ops.push(json!(["create", base + 3, "Box", {"style": 33}]));
            ops.push(json!(["create", base + 4, "Box", {"style": 34, "part": "thumb"}]));
            ops.push(json!(["create", base + 5, "Text", {"style": 35, "part": "value", "maxLines": 1}]));
            for (p, c) in
                [(base, base + 1), (base + 1, base + 2), (base + 2, base + 3), (base + 3, base + 4), (base, base + 5)]
            {
                ops.push(json!(["insert", p, c, 0]));
            }
        }
        ops.push(json!([
            "create",
            base + 10,
            "Keybind",
            with(with(common.clone(), json!({"style": style(json!([10, 36]))})), json!({"value": "F"}))
        ]));
        ops.push(json!(["insert", 2, base + 10, 0]));
        if !bare {
            ops.push(json!(["create", base + 11, "Text", {"style": 37, "maxLines": 1}]));
            ops.push(json!(["text", base + 11, "F"]));
            ops.push(json!(["create", base + 12, "Text", {"style": 38, "maxLines": 1}]));
            ops.push(json!(["text", base + 12, "Press a key"]));
            ops.push(json!(["insert", base + 10, base + 11, 0]));
            ops.push(json!(["insert", base + 10, base + 12, 0]));
        }
        ops.push(json!([
            "create",
            base + 20,
            "TextInput",
            with(with(common, json!({"style": style(json!([10]))})), json!({"value": "Link", "placeholder": "Name"}))
        ]));
        ops.push(json!(["insert", 2, base + 20, 0]));
    }
    ops.push(json!(["mount", 1, "window", {"focus": true}]));
    Value::Array(ops)
}

fn main() {
    let dir = std::path::PathBuf::from(std::env::args().nth(1).unwrap_or_else(|| ".".into()));
    let bare = std::env::args().nth(2).as_deref() == Some("bare");
    for theme in 0..3 {
        for keys in [false, true] {
            let mut core = Core::new();
            let mut shadow = Shadow::default();
            core.apply(Msg::Theme(theme));
            let changes = shadow.commit(&scene(bare), ALL, &|_| Ok(())).expect("a batch UI keeps");
            core.apply(Msg::Batch { mod_serial: 1, id: Arc::from("choice"), name: Arc::from("Choice"), changes });
            let mut tex = game_ui::reference::Textures::default();
            let mut last = None;
            let mut step = |core: &mut Core, i: Input| {
                if let Some(f) = core.tick(&Input { dt: 1.0 / 60.0, ..i }, W, H) {
                    tex.take(&f);
                    last = Some(f);
                }
            };
            step(&mut core, Input::default());
            step(&mut core, Input::default());
            // (the pointer over the first Choice; or the keys' focus on it)
            let mid = core.middle_of((1, 20)).expect("the first Choice");
            if keys {
                step(&mut core, Input { pointer: [1.0, 1.0], flags: flag::POINTER_IN, ..Input::default() });
                step(&mut core, Input { nav: nav::UP, ..Input::default() });
            } else {
                step(&mut core, Input { pointer: [1.0, 1.0], flags: flag::POINTER_IN, ..Input::default() });
                step(&mut core, Input { pointer: mid, flags: flag::POINTER_IN, ..Input::default() });
            }
            let rest = if keys { [1.0, 1.0] } else { mid };
            for _ in 0..30 {
                step(&mut core, Input { pointer: rest, flags: flag::POINTER_IN, ..Input::default() });
            }
            let f = last.take().expect("a frame");
            let pic = game_ui::reference::render(&f, &tex);
            let mode = if keys { "keys" } else { "pointer" };
            let name =
                format!("choice_{}_{mode}.png", ["dark", "classic", "blue"][usize::try_from(theme).unwrap_or(0)]);
            std::fs::write(dir.join(&name), pic.png()).expect("the PNG written");
            println!("{}", dir.join(name).display());
        }
    }
}
