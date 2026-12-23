//! The texture data heap's compaction, asked for once in a while and not at every frame.
//!
//! The game keeps its textures' storage in one heap (2,400 MB; in Castle Town's market it stays at its line of 5 %
//! free). Its manager's per-frame step (f_80797240) asks the heap's Compaction thread for a round whenever none is
//! running (the manager's flag bit 1, which its setup always sets), and each texture a round moved is finalized and
//! made again at its new address (f_80797da0). On the console that is a copy and a new texture object. Here, where the
//! renderer does not keep a moved texture's image (below), each is a new one to it: its storage hashed to find the image it had, an image made and
//! that one's copied in, and the bytes the game moved synced to the mirrors. Standing in the market that was a batch of
//! about 23 textures (10 MB) every 9 frames or so, 3 to 5 ms in that frame, and those frames were the long ones.
//!
//! With a gap (a second, unless `HOS_TEX_COMPACT_MS` says otherwise), the manager asks for a round only when the last
//! one it asked for is that long ago: the heap is still compacted, less often. The round itself is the game's,
//! untouched: what it moves, how much, and how its textures are made again.
//!
//! `HOS_TEX_COMPACT_MS=<ms>`: at least that long between two rounds (1000 with no switch); 0: at every frame, as the
//! game has it; off: never. (The default, standing in Castle Town's market, 9950X3D and RTX 4070 SUPER, two runs a
//! setting: frames of 16.7 ms or more 11.0 and 9.8 % at every frame, 1.4 and 1.4 % at 1000, 1.7 and 1.3 % at 3000, 3.0
//! and 1.2 % never. 1000 keeps the heap compacted, 50 to 88 rounds in those runs, for the same frames as never.)
//!
//! The game says each move itself: f_80797da0 goes through a copied round's textures and gives each its new address. The
//! renderer is told there (texture.compactPublish, texture.compactMove, texture.compactMade), and just before each copy
//! (texture.compactCopyOut, texture.compactCopyBack), and the texture keeps its image over the move (`RX_VK_TEX_MOVES`, gpu/vk/tex_move.h).

use std::sync::OnceLock;

use game_sites::{SiteCx, SiteFn};
use guest::GuestCtx;

use crate::fixes::high_fps::{MovieTime, SpinCell};
use crate::layout::fixes::tex_compact as layout;

/// The gap with no switch, in ms.
pub const DEFAULT_MS: i64 = 1000;

/// When the last round was asked for, if one was.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Compact {
    /// When the last round was asked for.
    pub last_ns: i64,
    /// One was: `last_ns` holds a time.
    pub asked: bool,
}

/// Whether the manager may ask for a round now (`game_tex_compact_due`); a yes is taken as asked. `gap_ns`: 0, every
/// frame no round is running, as the game has it; below 0, never; else at least that long from one round's start to
/// the next. `now_ns`: any clock that does not go back.
pub fn due_rule(s: &mut Compact, gap_ns: i64, now_ns: i64) -> bool {
    if gap_ns == 0 {
        return true;
    }
    if gap_ns < 0 {
        return false;
    }
    if s.asked && now_ns - s.last_ns < gap_ns {
        return false;
    }
    *s = Compact { last_ns: now_ns, asked: true };
    true
}

/// The switch's text as a gap in ns (`game_tex_compact_gap_ns`): not set or empty, `default_ms`; a whole number of
/// milliseconds (0: the game's own); `off` or `never` or a negative number: never (-1); anything else: `default_ms`.
#[must_use]
pub fn gap_ns(value: Option<&str>, default_ms: i64) -> i64 {
    if let Some(v) = value.filter(|v| !v.is_empty()) {
        if v == "off" || v == "never" {
            return -1;
        }
        let (neg, digits) = v.strip_prefix('-').map_or((false, v), |d| (true, d));
        // (the C's loop: digits while the number is under 1e9; a longer one is not all read, and is the default)
        let mut n: i64 = 0;
        let mut read = 0;
        for b in digits.bytes() {
            if !b.is_ascii_digit() || n >= 1_000_000_000 {
                break;
            }
            n = n * 10 + i64::from(b - b'0');
            read += 1;
        }
        if read > 0 && read == digits.len() {
            return if neg && n != 0 { -1 } else { n * 1_000_000 };
        }
    }
    if default_ms < 0 { -1 } else { default_ms * 1_000_000 }
}

/// The gap, read once (and said in the log).
fn gap() -> i64 {
    static GAP: OnceLock<i64> = OnceLock::new();
    *GAP.get_or_init(|| {
        let g = gap_ns(host_sys::paths::switch("HOS_TEX_COMPACT_MS").as_deref(), DEFAULT_MS);
        if g < 0 {
            host_sys::log::info(
                "tex: the game's texture heap is never compacted (HOS_TEX_COMPACT_MS=off; 0: at every frame, the \
                 game's own)",
            );
        } else if g > 0 {
            host_sys::log::info(&format!(
                "tex: the game's texture heap is compacted at most every {} ms (HOS_TEX_COMPACT_MS; 0: at every frame, \
                 the game's own; off: never)",
                g / 1_000_000
            ));
        }
        g
    })
}

/// The rule's state: [`Compact`] (2 words), its [`MovieTime`] (3), and the log's counts (2).
static STATE: SpinCell<7> = SpinCell::new();

/// Whether f_80797240 may ask for a compaction round now (`hos_game_tex_compact_due`).
#[must_use]
pub fn due() -> bool {
    let wall = host_sys::time::now_ns();
    let gap = gap();
    let (due, said) = STATE.with(|w| {
        let mut time = MovieTime::from_words([w[2], w[3], w[4]]);
        let now = time.now(wall);
        [w[2], w[3], w[4]] = time.to_words();
        let mut s = Compact { last_ns: w[0] as i64, asked: w[1] != 0 };
        let due = due_rule(&mut s, gap, now);
        w[0] = s.last_ns as u64;
        w[1] = u64::from(s.asked);
        w[5] += 1;
        w[6] += u64::from(due);
        // (with a gap, every 3,600 asks: how many rounds the manager was let ask for)
        let said = (gap != 0 && w[5] % 3600 == 0).then_some((w[6], w[5]));
        (due, said)
    });
    if let Some((yes, calls)) = said {
        host_sys::log::info(&format!(
            "tex: the game's texture heap: {yes} compaction rounds asked for in {calls} frames without one running"
        ));
    }
    due
}

/// texture.compactAsk (branch, before `tbz w8, #1` past the ask): taken (no ask) when the flag is set but the rule
/// says not now; with the flag clear the `tbz`'s own test takes it, and the rule is not asked.
fn compact_ask_site(g: &GuestCtx<'_>) -> i32 {
    i32::from(g.x(layout::FLAGS_REG) & layout::FLAG_ASK != 0 && !due())
}

pub(crate) fn on_texture_compact_ask(cx: &mut SiteCx<'_, '_>) -> i32 {
    compact_ask_site(cx.guest())
}

/// A copy into the work area: from where, to where, how many bytes.
fn copy_out(g: &GuestCtx<'_>) -> Option<(u64, u64, u64)> {
    let [block, offset] = layout::COPY_SRC_REGS.map(|r| g.x(r));
    let copy = g.x(layout::COPY_REG);
    Some((block.checked_add(offset)?, layout::COPY_WORK.read_ptr(copy)?, layout::COPY_BYTES.read(copy)?))
}

/// A copy out of the work area: the same.
fn copy_back(g: &GuestCtx<'_>) -> Option<(u64, u64, u64)> {
    let copy = g.x(layout::COPY_REG);
    Some((layout::COPY_WORK.read_ptr(copy)?, layout::COPY_BACK_TO.read_ptr(copy)?, layout::COPY_BYTES.read(copy)?))
}

/// texture.compactCopyOut (after `ldr x8, [x8, #0x18]`): a copy into the work area comes next.
pub(crate) fn on_texture_compact_copy_out(cx: &mut SiteCx<'_, '_>) -> i32 {
    if let Some((src, dst, bytes)) = copy_out(cx.guest()) {
        host_sys::textures::storage_copying(src, dst, bytes);
    }
    0
}

/// texture.compactCopyBack (after `ldr x0, [x22, #0x90]`): a copy to a texture's new place comes next.
pub(crate) fn on_texture_compact_copy_back(cx: &mut SiteCx<'_, '_>) -> i32 {
    if let Some((src, dst, bytes)) = copy_back(cx.guest()) {
        host_sys::textures::storage_copying(src, dst, bytes);
    }
    0
}

/// texture.compactPublish (after `ldr x24, [x8, #0x78]`): a round is copied, its textures get their new addresses next.
pub(crate) fn on_texture_compact_publish(_cx: &mut SiteCx<'_, '_>) -> i32 {
    host_sys::textures::storage_moves();
    0
}

/// The move texture.compactMove is about to make: from where, to where, how many bytes, and whether into the work area.
/// `None` for one whose copy is not done, or that cannot be read: the renderer makes that texture anew.
fn the_move(g: &GuestCtx<'_>) -> Option<(u64, u64, u64, bool)> {
    let m = g.x(layout::MOVE_REG);
    let copy = layout::MOVE_COPY.read_ptr(m)?;
    let to_work = match layout::COPY_STATE.read(copy)? {
        layout::COPIED_OUT | layout::MADE_OUT => true,
        layout::COPIED_BACK | layout::MADE_BACK => false,
        _ => return None,
    };
    Some((layout::MOVE_FROM.read_ptr(m)?, g.x(layout::TO_REG), layout::COPY_BYTES.read(copy)?, to_work))
}

/// texture.compactMove (after `ldr x10, [x8, #8]`): the texture gets its new address next.
pub(crate) fn on_texture_compact_move(cx: &mut SiteCx<'_, '_>) -> i32 {
    if let Some((from, to, bytes, to_work)) = the_move(cx.guest()) {
        host_sys::textures::storage_moving(from, to, bytes, to_work);
    }
    0
}

/// texture.compactMade (after `ldr x8, [x21, #0x190]`): the texture is made again there.
pub(crate) fn on_texture_compact_made(_cx: &mut SiteCx<'_, '_>) -> i32 {
    host_sys::textures::storage_moved();
    0
}

/// This module's engine callbacks, by site (for `engine::install`).
pub(crate) const ENGINE_CALLBACKS: &[(&str, SiteFn)] = &[
    ("texture.compactAsk", on_texture_compact_ask),
    ("texture.compactCopyOut", on_texture_compact_copy_out),
    ("texture.compactCopyBack", on_texture_compact_copy_back),
    ("texture.compactPublish", on_texture_compact_publish),
    ("texture.compactMove", on_texture_compact_move),
    ("texture.compactMade", on_texture_compact_made),
];

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_round_is_asked_for_once_a_gap() {
        let mut s = Compact::default();
        let gap = 1_000_000_000;
        assert!(due_rule(&mut s, gap, 5));
        assert!(!due_rule(&mut s, gap, 5 + gap - 1));
        assert!(due_rule(&mut s, gap, 5 + gap));
        assert!(due_rule(&mut s, 0, 6), "0: every frame");
        assert!(!due_rule(&mut s, -1, i64::MAX), "never");
    }

    #[test]
    fn the_switch_reads_as_the_c_read_it() {
        assert_eq!(gap_ns(None, 1000), 1_000_000_000);
        assert_eq!(gap_ns(Some(""), 1000), 1_000_000_000);
        assert_eq!(gap_ns(Some("250"), 1000), 250_000_000);
        assert_eq!(gap_ns(Some("0"), 1000), 0);
        assert_eq!(gap_ns(Some("off"), 1000), -1);
        assert_eq!(gap_ns(Some("never"), 1000), -1);
        assert_eq!(gap_ns(Some("-5"), 1000), -1);
        assert_eq!(gap_ns(Some("-0"), 1000), 0);
        assert_eq!(gap_ns(Some("OFF"), 1000), 1_000_000_000, "the words are lower case only");
        assert_eq!(gap_ns(Some("12ms"), 1000), 1_000_000_000);
        assert_eq!(gap_ns(Some("10000000000"), 1000), 1_000_000_000, "past 1e9: not all read");
        assert_eq!(gap_ns(None, -1), -1);
    }

    #[test]
    fn a_move_is_read_from_the_games_own_records() {
        use host_sys::fake;
        const MOVE: u64 = 0x10_0000;
        const COPY: u64 = 0x20_0000;
        let read = |state: u8| {
            fake::reset();
            fake::map(MOVE, 0x40);
            fake::map(COPY, 0x70);
            fake::write_u64(MOVE, 0x10_aa35_0200);
            fake::write_u64(MOVE + 0x28, COPY);
            fake::write_u64(COPY + 0x28, 0x15600);
            fake::write(COPY, &[state]);
            let mut raw = guest::Ctx::zeroed();
            raw.x[8] = MOVE;
            raw.x[10] = 0x11_4035_0000;
            the_move(&GuestCtx::new(&mut raw))
        };
        let moved = |work| Some((0x10_aa35_0200, 0x11_4035_0000, 0x15600, work));
        assert_eq!((read(2), read(3)), (moved(true), moved(true)));
        assert_eq!((read(7), read(8)), (moved(false), moved(false)));
        for not_copied in [0, 1, 4, 5, 6, 9] {
            assert_eq!(read(not_copied), None, "state {not_copied}");
        }
        fake::reset();
        let mut raw = guest::Ctx::zeroed();
        assert_eq!(the_move(&GuestCtx::new(&mut raw)), None);
    }

    #[test]
    fn a_copys_source_is_read_from_the_games_own_records() {
        use host_sys::fake;
        const COPY: u64 = 0x20_0000;
        fake::reset();
        fake::map(COPY, 0x70);
        fake::write_u64(COPY + 0x28, 0x15600);
        fake::write_u64(COPY + 0x38, 0x10_bb00_0200);
        fake::write_u64(COPY + 0x40, 0x11_4035_0000);
        let mut raw = guest::Ctx::zeroed();
        raw.x[27] = COPY;
        raw.x[8] = 0x10_aa35_0000;
        raw.x[9] = 0x200;
        assert_eq!(copy_out(&GuestCtx::new(&mut raw)), Some((0x10_aa35_0200, 0x11_4035_0000, 0x15600)));
        assert_eq!(copy_back(&GuestCtx::new(&mut raw)), Some((0x11_4035_0000, 0x10_bb00_0200, 0x15600)));
        fake::reset();
        assert_eq!(copy_out(&GuestCtx::new(&mut raw)), None);
        assert_eq!(copy_back(&GuestCtx::new(&mut raw)), None);
    }

    #[test]
    fn the_ask_is_left_to_the_game_when_its_flag_is_clear() {
        let mut raw = guest::Ctx::zeroed();
        raw.x[8] = 0;
        assert_eq!(compact_ask_site(&GuestCtx::new(&mut raw)), 0);
    }
}
