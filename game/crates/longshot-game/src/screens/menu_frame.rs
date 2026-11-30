//! The Insert menu's frame around the page it hosts (`system/menu`'s, or the engine's fallback page while the menu's
//! system mods do not run): the game dimmed, the column, the banner with the logo and the build's name, the focused
//! control's help box, and the prompt bar. Built here on UI (an engine screen, under the hosted page, which the
//! renderer draws over it), so the menu needs no drawing of the renderer's own and its frame shows whether the script
//! runtime runs or not. Laid out as the renderer lays out the page: its unit and margin (`MkwUiInput.menu_unit`,
//! `menu_safe`), the column of a 16:9 screen in the window's middle.

use std::sync::Arc;

use api::json::string as js;
use game_ui::core::Msg;
use game_ui::ops::{Change, Surface};
use game_ui::shadow::{Grants, Shadow};

/// The engine tree's id.
pub const ID: &str = "engine:menu-frame";
/// Its UI serial (past any mod's, beside the start-up screen's).
pub const SERIAL: u32 = api::services::ui::SERIAL_BIT | 0x7fff_ff01;
/// The logo's image id.
const LOGO_ID: u32 = 0x7fff_ff01; // (below MKW_UI_PAGE_BIT)
const LOGO_SRC: &str = "longshot.png";

/// What the frame is drawn from.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct FrameIn {
    /// The window, pixels.
    pub w: f32,
    /// Its height.
    pub h: f32,
    /// The menu's unit (pixels per point) and margin, pixels.
    pub unit: f32,
    /// The margin.
    pub safe: f32,
    /// The hosted page shows (else the menu is starting: "The menu is starting.").
    pub hosted: bool,
    /// The focused control's name and help.
    pub label: String,
    /// Its help.
    pub help: String,
    /// A text field is typed into.
    pub typing: bool,
    /// The build's name and a run's.
    pub version: String,
    /// A development run's name.
    pub run_name: String,
    /// The menu's language.
    pub lang: String,
}

/// A batch's builder.
#[derive(Default)]
struct Tree {
    ops: Vec<String>,
    next: u32,
    styles: u32,
}

impl Tree {
    /// A node of `ty` under `parent` (0: a root) in its own style `def`.
    fn node(&mut self, parent: u32, ty: &str, def: &str, extra: &str) -> u32 {
        self.styles += 1;
        let sid = self.styles;
        self.ops.push(format!("[\"style\",{sid},{{{def}}}]"));
        self.next += 1;
        let id = self.next;
        self.ops.push(format!("[\"create\",{id},\"{ty}\",{{\"style\":{sid}{extra}}}]"));
        if parent != 0 {
            self.ops.push(format!("[\"insert\",{parent},{id},0]"));
        }
        id
    }

    fn text(&mut self, parent: u32, def: &str, t: &str) -> u32 {
        let id = self.node(parent, "Text", def, "");
        self.ops.push(format!("[\"text\",{id},{}]", js(t)));
        id
    }
}

/// `[left, top, width, height]` in virtual px as a style's absolute place.
fn place(r: [f32; 4]) -> String {
    format!(
        "\"position\":\"absolute\",\"inset\":{{\"left\":{:.1},\"top\":{:.1}}},\"size\":{{\"width\":{:.1},\"height\":{:.1}}}",
        r[0],
        r[1],
        r[2].max(0.0),
        r[3].max(0.0)
    )
}

/// The frame's batch for `f`, its root's id with it.
#[must_use]
#[allow(clippy::too_many_lines, reason = "one frame, top to bottom")]
pub fn build(f: &FrameIn) -> (String, u32) {
    let tr = |en: &str| crate::engine_text::text_in(&f.lang, en);
    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, reason = "a window's size, at least 1")]
    let (scale, _) = game_ui::core::screen_for(f.w.max(1.0) as u32, f.h.max(1.0) as u32);
    let v = |px: f32| px / scale.max(1e-3); // (pixels to virtual px)
    let s = f.unit.max(0.1);
    let safe = f.safe.max(0.0);
    // (the renderer's own layout, vk_menu.cpp: the column of a 16:9 screen, the banner, the columns, the prompt strip)
    let cw = f.w.min((f.h * 16.0 / 9.0 + 0.5).floor());
    let ox = ((f.w - cw) * 0.5).floor();
    let hh = (52.0 * s).max(safe + 36.0 * s);
    let x0 = safe + 6.0 * s;
    let x1 = (cw - safe).min((cw * 0.585).max(x0 + 560.0 * s));
    let (mut hx0, mut hx1) = (x1 + 28.0 * s, cw - safe);
    let narrow = hx1 - hx0 < 260.0 * s;
    if narrow {
        (hx0, hx1) = (x0 + 20.0 * s, x1 - 20.0 * s);
    }
    let bar_top = f.h - safe - 27.0 * s - 12.0 * s;
    let mut bottom = (f.h - safe).min(bar_top) - 10.0 * s;
    if narrow {
        bottom = bar_top.min(f.h - safe) - (bottom - hh) * 0.4 - 16.0 * s;
    }
    let mut t = Tree { ops: vec!["[\"reset\"]".to_owned()], ..Tree::default() };
    let root = t.node(0, "Box", r#""size":{"width":"100%","height":"100%"},"background":"$shade""#, "");
    // (the column, under the page)
    t.node(
        root,
        "Box",
        &format!(
            "{},\"background\":\"$surface\",\"border\":{{\"left\":{b:.1},\"right\":{b:.1}}},\"borderColor\":\"$border\",\"boxShadow\":{{\"x\":{sx:.1},\"y\":0,\"blur\":{sb:.1},\"color\":\"$shade\"}}",
            place([v(ox + x0), v(hh), v(x1 - x0), v(f.h - hh)]),
            b = v(2.0 * s).max(1.0),
            sx = v(6.0 * s),
            sb = v(28.0 * s)
        ),
        "",
    );
    // (the banner: the logo and its name at the left, the build's name at the right; the page's tabs between, drawn
    // by the renderer from the hosted page's bar)
    let banner = t.node(
        root,
        "Box",
        &format!(
            "{},\"background\":\"$surfaceRaised\",\"border\":{{\"bottom\":{:.1}}},\"borderColor\":\"$border\",\"flexDirection\":\"row\",\"alignItems\":\"center\",\"justifyContent\":\"spaceBetween\",\"padding\":{{\"left\":{p:.1},\"right\":{p:.1}}}",
            place([v(ox), 0.0, v(cw), v(hh)]),
            v(3.0 * s).max(1.0),
            p = v(safe)
        ),
        "",
    );
    let side = v(cw * 0.25 - 60.0 * s - safe).max(0.0);
    let left = t.node(
        banner,
        "Box",
        &format!("\"flexDirection\":\"row\",\"alignItems\":\"center\",\"gap\":{:.1},\"maxSize\":{{\"width\":{side:.1}}},\"overflow\":\"hidden\"", v(10.0 * s)),
        "",
    );
    let lh = v(30.0 * s);
    t.node(
        left,
        "Image",
        &format!("\"size\":{{\"width\":{lh:.1},\"height\":{lh:.1}}},\"flexShrink\":0"),
        &format!(",\"src\":{},\"fit\":\"contain\"", js(LOGO_SRC)),
    );
    t.text(left, &format!("\"fontSize\":{:.1},\"fontWeight\":\"bold\",\"color\":\"$ink\"", v(24.0 * s)), "Longshot");
    let right = t.node(
        banner,
        "Box",
        &format!("\"flexDirection\":\"column\",\"alignItems\":\"end\",\"maxSize\":{{\"width\":{side:.1}}}"),
        "",
    );
    t.text(right, &format!("\"fontSize\":{:.1},\"color\":\"$muted\"", v(15.0 * s)), &f.version);
    if !f.run_name.is_empty() {
        t.text(right, &format!("\"fontSize\":{:.1},\"color\":\"$muted\",\"opacity\":0.8", v(13.0 * s)), &f.run_name);
    }
    if !f.hosted {
        // (no page yet: the engine mounts the fallback's as soon as the menu's system mods are found not to run)
        t.text(
            root,
            &format!(
                "{},\"fontSize\":{:.1},\"color\":\"$muted\"",
                place([v(ox + x0 + 44.0 * s), v(hh + 48.0 * s), v(x1 - x0 - 60.0 * s), v(40.0 * s)]),
                v(18.0 * s)
            ),
            &tr("The menu is starting."),
        );
    }
    // (the help box: the focused control's name and help, and how a text field is typed into)
    let hint = f.typing.then(|| tr("Type it: Enter sets it, Esc puts it back."));
    if f.hosted && (!f.label.is_empty() || !f.help.is_empty() || hint.is_some()) {
        let (top, end, justify) = if narrow {
            (bottom + 8.0 * s, bar_top - 10.0 * s, "start")
        } else {
            (hh + 18.0 * s, bar_top - 12.0 * s, "center")
        };
        let room = t.node(
            root,
            "Box",
            &format!(
                "{},\"flexDirection\":\"column\",\"justifyContent\":\"{justify}\"",
                place([v(ox + hx0), v(top), v(hx1 - hx0), v(end - top)])
            ),
            "",
        );
        let pad = v(24.0 * s);
        let b = t.node(
            room,
            "Box",
            &format!(
                "\"flexDirection\":\"column\",\"gap\":{:.1},\"padding\":{{\"left\":{pad:.1},\"right\":{pad:.1},\"top\":{p2:.1},\"bottom\":{p2:.1}}},\"background\":\"$surfaceRaised\",\"borderRadius\":\"$radius\",\"border\":{:.1},\"borderColor\":\"$border\",\"boxShadow\":{{\"y\":{:.1},\"blur\":{:.1},\"color\":\"$shade\"}},\"overflow\":\"hidden\",\"maxSize\":{{\"height\":\"100%\"}}",
                v(10.0 * s),
                v(1.5 * s).max(1.0),
                v(4.0 * s),
                v(18.0 * s),
                p2 = v(22.0 * s)
            ),
            "",
        );
        if !f.label.is_empty() {
            t.text(b, &format!("\"fontSize\":{:.1},\"fontWeight\":\"bold\",\"color\":\"$ink\"", v(21.0 * s)), &f.label);
        }
        if !f.help.is_empty() {
            t.text(b, &format!("\"fontSize\":{:.1},\"color\":\"$ink\",\"lineHeight\":1.3", v(18.0 * s)), &f.help);
        }
        if let Some(h) = &hint {
            let row = t.node(
                b,
                "Box",
                &format!("\"flexDirection\":\"row\",\"gap\":{:.1},\"alignItems\":\"stretch\"", v(12.0 * s)),
                "",
            );
            t.node(
                row,
                "Box",
                &format!(
                    "\"size\":{{\"width\":{:.1}}},\"background\":\"$accent\",\"borderRadius\":1",
                    v(2.5 * s).max(1.0)
                ),
                "",
            );
            t.text(
                row,
                &format!("\"flexShrink\":1,\"fontSize\":{:.1},\"color\":\"$muted\",\"lineHeight\":1.3", v(16.0 * s)),
                h,
            );
        }
    }
    // (the prompts at the bottom right, on a solid strip across the page's width, under the column and the help box: the label before its button, as the game's own)
    let prompts: Vec<(&str, String)> = if !f.hosted {
        vec![("back", tr("Close"))]
    } else if f.typing {
        vec![("confirm", tr("Set")), ("back", tr("Put back"))]
    } else {
        vec![
            ("updown", tr("Choose")),
            ("leftright", tr("Change")),
            ("confirm", tr("Select")),
            ("tabs", tr("Tabs")),
            ("back", tr("Back")),
        ]
    };
    let strip = t.node(
        root,
        "Box",
        &format!(
            "\"position\":\"absolute\",\"inset\":{{\"left\":{:.1},\"bottom\":0}},\"size\":{{\"width\":{:.1}}},\"flexDirection\":\"row\",\"alignItems\":\"center\",\"justifyContent\":\"end\",\"gap\":{:.1},\"padding\":{{\"left\":{:.1},\"right\":{:.1},\"top\":{:.1},\"bottom\":{:.1}}},\"background\":\"$surface\",\"border\":{{\"top\":{:.1}}},\"borderColor\":\"$border\"",
            v(ox),
            v(cw),
            v(26.0 * s),
            v(24.0 * s),
            v(safe + 10.0 * s),
            v(12.0 * s),
            v(safe + 5.0 * s),
            v(1.0 * s).max(1.0)
        ),
        "",
    );
    let px = v(17.0 * s);
    for (action, label) in &prompts {
        let p = t.node(
            strip,
            "Box",
            &format!("\"flexDirection\":\"row\",\"alignItems\":\"center\",\"gap\":{:.1}", v(8.0 * s)),
            "",
        );
        t.text(p, &format!("\"fontSize\":{px:.1},\"color\":\"$ink\""), label);
        t.node(
            p,
            "ButtonPrompt",
            &format!("\"fontSize\":{px:.1},\"color\":\"$ink\""),
            &format!(",\"action\":\"{action}\""),
        );
    }
    (format!("[{}]", t.ops.join(",")), root)
}

/// The frame's state between presents.
#[derive(Default)]
pub struct MenuFrame {
    shadow: Shadow,
    shown: Option<FrameIn>,
    logo_sent: bool,
}

impl MenuFrame {
    /// One present: the frame for `now` (`None`: the menu is closed) made the UI's, its messages handed to `send`.
    pub fn tick(&mut self, now: Option<FrameIn>, send: &mut dyn FnMut(Msg)) {
        if now == self.shown {
            return;
        }
        let Some(f) = now else {
            self.shown = None;
            self.shadow = Shadow::default();
            self.logo_sent = false;
            send(Msg::Gone(SERIAL));
            return;
        };
        let (ops, root) = build(&f);
        let Ok(batch) = serde_json::from_str::<serde_json::Value>(&ops) else { return };
        let mut changes = match self.shadow.commit(&batch, Grants::default(), &|_| Ok(())) {
            Ok(c) => c,
            Err(e) => {
                host_sys::log::warn(&format!("mods: UI: the menu's frame was refused: {e}"));
                self.shown = Some(f);
                return;
            }
        };
        changes.push(Change::Mount(root, Surface::Screen));
        send(Msg::Batch { mod_serial: SERIAL, id: Arc::from(ID), name: Arc::from("Longshot"), changes });
        if !self.logo_sent {
            self.logo_sent = true;
            if let Ok(img) = content::assets::png::decode_rgba(super::startup::LOGO_PNG, 1024) {
                send(Msg::Image {
                    mod_serial: SERIAL,
                    src: Arc::from(LOGO_SRC),
                    id: LOGO_ID,
                    width: img.width,
                    height: img.height,
                    rgba: Arc::from(img.rgba),
                });
            }
        }
        self.shown = Some(f);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn input(hosted: bool, typing: bool, w: f32) -> FrameIn {
        FrameIn {
            w,
            h: 1080.0,
            unit: 1080.0 / 720.0 * 0.9,
            safe: 27.0,
            hosted,
            label: "Output resolution".into(),
            help: "The size of the picture.".into(),
            typing,
            version: "v3.0.0".into(),
            run_name: "a run's \"name\"".into(),
            lang: "en".into(),
        }
    }

    #[test]
    fn every_frame_is_a_batch_ui_takes() {
        for (hosted, typing, w) in
            [(false, false, 1920.0), (true, false, 1920.0), (true, true, 2560.0), (true, false, 900.0)]
        {
            let (ops, _) = build(&input(hosted, typing, w));
            let v: serde_json::Value = serde_json::from_str(&ops).unwrap();
            Shadow::default().commit(&v, Grants::default(), &|_| Ok(())).unwrap();
        }
    }

    #[test]
    fn the_frame_is_sent_again_only_on_a_change_and_goes_when_the_menu_closes() {
        let mut m = MenuFrame::default();
        let mut sent = Vec::new();
        m.tick(Some(input(true, false, 1920.0)), &mut |x| sent.push(x));
        assert_eq!(sent.len(), 2);
        sent.clear();
        m.tick(Some(input(true, false, 1920.0)), &mut |x| sent.push(x));
        assert!(sent.is_empty());
        m.tick(None, &mut |x| sent.push(x));
        assert!(matches!(sent[..], [Msg::Gone(SERIAL)]));
    }
}
