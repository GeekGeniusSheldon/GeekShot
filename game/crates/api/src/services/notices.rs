//! Notices: short messages on screen that any mod with `ui.hud` posts (`longshot/ui`'s `notify`, a native mod's
//! [`super::ModApi::notify`]), drawn by the engine in one HUD tree of its own (`engine:notices`), at the top of the
//! screen in the player's theme, newest first.
//!
//! The bounds keep a busy mod from filling the screen: [`PER_MOD`] notices a mod at once and [`ON_SCREEN`] in all (the
//! oldest makes way), [`SECONDS_MIN`] to [`SECONDS_MAX`] seconds each, [`TEXT_MAX`] characters. A notice posted with
//! the key of one of the mod's that still shows replaces its text and starts its time again. A mod's notices go when it
//! stops. docs/modding/ui.md#notices.
//!
//! [`Board`] is the notices and the UI batches that draw them, without the game; [`Services`] gives it the clock, the
//! journal and the UI's channel.

use std::collections::HashMap;
use std::fmt::Write as _;

use game_sites::MainThread;
use game_ui::shadow::Grants;

use crate::bindings::Permission;
use crate::call::{CallCx, ModId};
use crate::error::{ApiError, ApiResult};
use crate::json::string as js;

use super::Services;

/// The engine tree's id.
pub const ID: &str = "engine:notices";
/// A mod's notices on screen at once.
pub const PER_MOD: usize = 3;
/// Notices on screen at once, every mod's.
pub const ON_SCREEN: usize = 5;
/// A notice's time when none is asked.
pub const SECONDS_DEFAULT: f64 = 3.0;
/// The shortest time.
pub const SECONDS_MIN: f64 = 1.0;
/// The longest time.
pub const SECONDS_MAX: f64 = 10.0;
/// A notice's characters; a longer text is cut, an ellipsis at its end.
pub const TEXT_MAX: usize = 200;
/// A key's most bytes.
pub const KEY_MAX: usize = 64;

/// The tree's column and a notice's card.
const COLUMN: u32 = 1;
const CARD: u32 = 2;
const COLUMN_STYLE: &str = r#"{"flexDirection":"column","alignItems":"center","gap":"$space.2"}"#;
const CARD_STYLE: &str = r#"{"background":"$surfaceRaised","color":"$ink","padding":{"left":"$space.4","right":"$space.4","top":"$space.2","bottom":"$space.2"},"borderRadius":"$radius","border":2,"borderColor":"$border","maxSize":{"width":640},"enter":{"opacity":0,"translate":{"y":-16},"duration":0.2,"easing":"ease-out"}}"#;
/// The column's node.
const ROOT: u32 = 1;

#[derive(Debug, Clone)]
struct Notice {
    owner: ModId,
    key: Option<String>,
    until_ns: i64,
    /// Its card's node; its text's is the next one.
    node: u32,
}

/// The notices showing, newest first.
#[derive(Debug, Default)]
pub struct Board {
    list: Vec<Notice>,
    /// The last node's id handed out.
    last: u32,
    /// The column is made and mounted.
    mounted: bool,
}

/// The seconds a notice shows for `asked`.
#[must_use]
pub fn seconds_of(asked: Option<f64>) -> f64 {
    asked.filter(|s| s.is_finite()).map_or(SECONDS_DEFAULT, |s| s.clamp(SECONDS_MIN, SECONDS_MAX))
}

/// `text` as one paragraph (a line break is a space: a notice cannot be made tall) of at most [`TEXT_MAX`] characters.
fn cut(text: &str) -> String {
    let text: String =
        text.chars().map(|c| if c.is_control() || matches!(c, '\u{2028}' | '\u{2029}') { ' ' } else { c }).collect();
    if text.chars().count() <= TEXT_MAX {
        return text;
    }
    let mut out: String = text.chars().take(TEXT_MAX - 1).collect();
    out.push('\u{2026}');
    out
}

impl Board {
    /// Whether none shows.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.list.is_empty()
    }

    /// `owner`'s notices showing.
    #[must_use]
    pub fn count_of(&self, owner: &ModId) -> usize {
        self.list.iter().filter(|n| &n.owner == owner).count()
    }

    /// Posts `text` for `owner` until `now_ns` and its seconds: the batch's ops that draw the change.
    pub fn post(
        &mut self,
        owner: &ModId,
        key: Option<&str>,
        text: &str,
        seconds: Option<f64>,
        now_ns: i64,
    ) -> Vec<String> {
        #[allow(clippy::cast_possible_truncation, reason = "at most SECONDS_MAX seconds in ns")]
        let until_ns = now_ns.saturating_add((seconds_of(seconds) * 1e9) as i64);
        let text = cut(text);
        if let Some(i) =
            key.and_then(|k| self.list.iter().position(|n| &n.owner == owner && n.key.as_deref() == Some(k)))
        {
            // (the newest again: first on screen, and the last to make way)
            let mut n = self.list.remove(i);
            n.until_ns = until_ns;
            let mut ops = vec![format!("[\"text\",{},{}]", n.node + 1, js(&text))];
            if let Some(first) = self.list.first().filter(|_| i != 0) {
                ops.push(format!("[\"insert\",{ROOT},{},{}]", n.node, first.node));
            }
            self.list.insert(0, n);
            return ops;
        }
        let mut ops = Vec::new();
        // (the oldest makes way: the mod's own first, then any's)
        if self.count_of(owner) >= PER_MOD
            && let Some(i) = self.list.iter().rposition(|n| &n.owner == owner)
        {
            ops.push(format!("[\"remove\",{}]", self.list.remove(i).node));
        }
        if self.list.len() >= ON_SCREEN
            && let Some(n) = self.list.pop()
        {
            ops.push(format!("[\"remove\",{}]", n.node));
        }
        if !self.mounted {
            self.mounted = true;
            self.last = ROOT;
            ops.push(format!("[\"style\",{COLUMN},{COLUMN_STYLE}]"));
            ops.push(format!("[\"style\",{CARD},{CARD_STYLE}]"));
            ops.push(format!("[\"create\",{ROOT},\"Box\",{{\"style\":{COLUMN}}}]"));
            ops.push(format!("[\"mount\",{ROOT},\"hud\",{{\"region\":\"top\"}}]"));
        }
        let (node, label) = (self.last + 1, self.last + 2);
        self.last = label;
        let before = self.list.first().map_or(0, |n| n.node);
        let mut line = format!("[\"create\",{node},\"Box\",{{\"style\":{CARD}}}]");
        let _ = write!(line, ",[\"create\",{label},\"Text\",{{\"maxLines\":3}}]");
        let _ = write!(line, ",[\"text\",{label},{}]", js(&text));
        let _ = write!(line, ",[\"insert\",{node},{label},0],[\"insert\",{ROOT},{node},{before}]");
        ops.push(line);
        self.list.insert(0, Notice { owner: owner.clone(), key: key.map(str::to_owned), until_ns, node });
        ops
    }

    /// The ops that take down every notice `gone` says; the whole tree once none is left.
    fn take_down(&mut self, gone: impl Fn(&Notice) -> bool) -> Vec<String> {
        let mut ops: Vec<String> =
            self.list.iter().filter(|n| gone(n)).map(|n| format!("[\"remove\",{}]", n.node)).collect();
        if ops.is_empty() {
            return ops;
        }
        self.list.retain(|n| !gone(n));
        if self.list.is_empty() {
            self.mounted = false;
            ops = vec!["[\"reset\"]".to_owned()];
        }
        ops
    }

    /// The ops for the notices whose time is over at `now_ns`.
    pub fn expire(&mut self, now_ns: i64) -> Vec<String> {
        self.take_down(|n| n.until_ns <= now_ns)
    }

    /// The ops for `owner`'s notices as it stops.
    pub fn gone(&mut self, owner: &ModId) -> Vec<String> {
        self.take_down(|n| &n.owner == owner)
    }
}

impl Services {
    /// A script's `notify(text, key, seconds)`, with `ui.hud`.
    pub fn ui_notify(&self, cx: &mut CallCx<'_>, text: &str, key: Option<&str>, seconds: Option<f64>) -> ApiResult<()> {
        let main = cx.main()?;
        let id = cx.mod_id.clone();
        if !self.holds_p(&id, Permission::UiHud) {
            return Err(ApiError::permission(Permission::UiHud.name()));
        }
        self.notify(main, &id, text, key, seconds)
    }

    /// Posts a notice for `owner`, whose permission the caller checked.
    pub(crate) fn notify(
        &self,
        main: &MainThread,
        owner: &ModId,
        text: &str,
        key: Option<&str>,
        seconds: Option<f64>,
    ) -> ApiResult<()> {
        if text.is_empty() {
            return Err(ApiError::argument("longshot/ui notify: the text is empty"));
        }
        if key.is_some_and(|k| k.len() > KEY_MAX) {
            return Err(ApiError::limit(format!("a notice's key is at most {KEY_MAX} bytes")));
        }
        let tree = ModId::new(ID);
        // (no UI thread: NotAvailableError before anything is kept)
        self.ui_made(main, &tree)?;
        if !self.notice_owners.borrow().contains_key(owner) {
            let o = owner.clone();
            let live = self.live_add(main, owner, "its notices".into(), move |s, main| s.notices_gone(main, &o));
            self.notice_owners.borrow_mut().insert(owner.clone(), live);
        }
        let ops = self.notices.borrow_mut().post(owner, key, text, seconds, host_sys::time::now_ns());
        self.notices_draw(&ops);
        Ok(())
    }

    /// Each frame: the notices whose time is over taken down.
    pub(crate) fn notices_frame(&self) {
        if self.notices.borrow().is_empty() {
            return;
        }
        let ops = self.notices.borrow_mut().expire(host_sys::time::now_ns());
        self.notices_draw(&ops);
    }

    /// A mod's notices taken down (its stop).
    fn notices_gone(&self, _main: &MainThread, owner: &ModId) {
        self.notice_owners.borrow_mut().remove(owner);
        let ops = self.notices.borrow_mut().gone(owner);
        self.notices_draw(&ops);
    }

    fn notices_draw(&self, ops: &[String]) {
        if ops.is_empty() {
            return;
        }
        let grants = Grants { hud: true, window: false, settings: false, world: false, pause: false };
        let batch = format!("[{}]", ops.join(","));
        if let Err(why) = self.ui_commit_text(&ModId::new(ID), grants, &batch, &[], &mut |_| false) {
            host_sys::log::warn(&format!("ui: the notices could not be drawn: {why}"));
        }
    }
}

/// The mods whose notices are journalled, by id.
pub(crate) type Owners = HashMap<ModId, crate::journal::LiveKey>;

#[cfg(test)]
mod tests {
    use super::*;

    const S: i64 = 1_000_000_000;

    fn shown(b: &Board) -> Vec<(&str, Option<&str>)> {
        b.list.iter().map(|n| (n.owner.as_str(), n.key.as_deref())).collect()
    }

    #[test]
    fn three_a_mod_the_oldest_making_way_and_five_in_all() {
        let (a, b, c) = (ModId::new("t/a"), ModId::new("t/b"), ModId::new("t/c"));
        let mut board = Board::default();
        for key in ["1", "2", "3", "4"] {
            board.post(&a, Some(key), "x", None, 0);
        }
        assert_eq!(shown(&board), [("t/a", Some("4")), ("t/a", Some("3")), ("t/a", Some("2"))]);
        for key in ["1", "2"] {
            board.post(&b, Some(key), "y", None, 0);
        }
        board.post(&c, None, "z", None, 0);
        assert_eq!(board.list.len(), ON_SCREEN);
        assert_eq!(board.count_of(&a), 2, "the oldest of all made way");
    }

    #[test]
    fn a_key_replaces_its_notice_and_starts_its_time_again() {
        let a = ModId::new("t/a");
        let mut board = Board::default();
        board.post(&a, Some("flight"), "on", Some(2.0), 0);
        let ops = board.post(&a, Some("flight"), "off", Some(2.0), S);
        assert_eq!(ops.len(), 1);
        assert!(ops[0].starts_with("[\"text\",") && ops[0].contains("off"), "{ops:?}");
        assert_eq!(board.list.len(), 1);
        assert!(board.expire(2 * S).is_empty(), "its time began again");
        assert_eq!(board.expire(3 * S), ["[\"reset\"]"], "the last one takes the tree with it");
        assert!(board.post(&a, None, "again", None, 4 * S).iter().any(|o| o.starts_with("[\"mount\"")));
    }

    #[test]
    fn a_replaced_notice_is_the_newest_again() {
        let a = ModId::new("t/a");
        let mut board = Board::default();
        for key in ["1", "2", "3"] {
            board.post(&a, Some(key), "x", None, 0);
        }
        assert!(board.post(&a, Some("1"), "y", None, 0).iter().any(|o| o.starts_with("[\"insert\",")));
        board.post(&a, Some("4"), "x", None, 0);
        assert_eq!(shown(&board), [("t/a", Some("4")), ("t/a", Some("1")), ("t/a", Some("3"))]);
    }

    #[test]
    fn the_time_is_one_to_ten_seconds_and_the_text_cut() {
        assert_eq!(cut("a\n\nb"), "a  b");
        assert_eq!(seconds_of(None), SECONDS_DEFAULT);
        assert_eq!(seconds_of(Some(0.1)), SECONDS_MIN);
        assert_eq!(seconds_of(Some(60.0)), SECONDS_MAX);
        assert_eq!(seconds_of(Some(f64::NAN)), SECONDS_DEFAULT);
        assert_eq!(cut(&"é".repeat(TEXT_MAX + 5)).chars().count(), TEXT_MAX);
    }

    #[test]
    fn a_stopped_mods_notices_go_alone() {
        let (a, b) = (ModId::new("t/a"), ModId::new("t/b"));
        let mut board = Board::default();
        board.post(&a, None, "x", None, 0);
        board.post(&b, None, "y", None, 0);
        assert_eq!(board.gone(&a).len(), 1);
        assert_eq!(shown(&board), [("t/b", None)]);
    }
}
