//! What a DualSense's R2 stands for: the item Link holds on ZR and its ammunition, read for the host's game-aware
//! triggers (`game_trigger_state`; host/rumble_renhdrum.c hands them to RenHDrum's trigger director, which does the
//! rest: the draw, the shot, the empty quiver, the strike).
//!
//! Read-only, bounded guest reads, any thread (the host's pad poll). `None` is "let both triggers go": no Link in play
//! (a load, the title screen), the pause menu or a panel page, or a wait for the ocarina's notes.
//!
//! Also the Hookshot's two optional controls on the same read ([`Assist`]): they change what the game is given, and are
//! off unless the player turns them on.
//!
//! Ported from RenHDrum's reference patch for Longshot (github.com/trzz1214/RenHDrum,
//! integrations/recomp-c/reference/longshot-reference.patch; GPL-3.0-or-later): the item codes, and the Hookshot controls' thresholds and rules.

use crate::flags::{FlagKind, GameData};
use crate::layout::player as layout;
use crate::video::{NoteWait, note_wait};

/// RenHDrum's item kinds (`include/renhdrum.h`'s `RENHDRUM_ITEM_*`): what the director does for each.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Item {
    /// Nothing R2 has a feel for: the triggers follow the vibration alone.
    #[default]
    None = 0,
    /// The slingshot and the bow: the pull draws, letting go shoots.
    Bow = 1,
    /// The Hookshot and Longshot: a notch to aim at, a shot at the end.
    AimTool = 2,
    /// Din's Fire: follows the game's vibration.
    Spell = 3,
    /// The Megaton Hammer: heavy, then the strike.
    Heavy = 4,
}

/// The item on ZR as R2 knows it.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Aim {
    /// Its kind.
    pub item: Item,
    /// Its ammunition; `None` when it has none or it was not read.
    pub ammo: Option<i64>,
}

/// Counts Link's hits from one look at his life to the next: what L2 pulses on.
#[derive(Debug, Default)]
pub struct Hits {
    life: Option<i64>,
    count: u32,
}

impl Hits {
    /// Nothing seen yet.
    #[must_use]
    pub const fn new() -> Self {
        Self { life: None, count: 0 }
    }

    /// The hits so far, with `life` now (quarter hearts; `None` out of play, which forgets it, so a loaded save with
    /// less life is no hit). A fall that leaves some is one.
    pub fn note(&mut self, life: Option<i64>) -> u32 {
        if let (Some(before), Some(now)) = (self.life, life)
            && now < before
            && now > 0
        {
            self.count = self.count.wrapping_add(1);
        }
        self.life = life;
        self.count
    }
}

/// The game's codes for the item on ZR (the word at `layout::ZR_ITEM`).
mod code {
    pub const SLINGSHOT: u32 = 0x04;
    pub const HOOKSHOT: u32 = 0x05;
    pub const LONGSHOT: u32 = 0x06;
    pub const HAMMER: u32 = 0x07;
    pub const DINS_FIRE: u32 = 0x0a;
    pub const BOW: u32 = 0x1e;
    pub const FIRE_ARROW: u32 = 0x2e;
    pub const ICE_ARROW: u32 = 0x2f;
    pub const LIGHT_ARROW: u32 = 0x30;
}

const ARROWS: &[u8] = b"PouchData.Item_Arrow_Normal.StockNum";
const SEEDS: &[u8] = b"PouchData.Item_DekuSeed.StockNum";

/// What a code stands for, and the pouch's count it shoots from.
fn kind(code: u32) -> (Item, Option<&'static [u8]>) {
    match code {
        code::SLINGSHOT => (Item::Bow, Some(SEEDS)),
        code::BOW | code::FIRE_ARROW | code::ICE_ARROW | code::LIGHT_ARROW => (Item::Bow, Some(ARROWS)),
        code::HOOKSHOT | code::LONGSHOT => (Item::AimTool, None),
        code::HAMMER => (Item::Heavy, None),
        code::DINS_FIRE => (Item::Spell, None),
        _ => (Item::None, None),
    }
}

/// The code of the item on ZR in the Link whose actor this is.
fn zr_code(actor: u64) -> Option<u32> {
    let components = layout::COMPONENTS.read(actor)?;
    let player = layout::COMPONENTS_PLAYER.read(components)?;
    layout::ZR_ITEM.read(player)
}

/// R2 now (see the module's notes). A mod's usable item on ZR has no feel of its own.
#[must_use]
pub fn read() -> Option<Aim> {
    let actor = crate::player::actor()?;
    if note_wait() == NoteWait::Buttons || crate::menus::up_now() {
        return None;
    }
    let Some(code) = zr_code(actor).filter(|_| !crate::equipment::custom_selected()) else {
        return Some(Aim::default());
    };
    let (item, stock) = kind(code);
    let ammo = stock.and_then(|name| GameData::current()?.number(FlagKind::Int, crate::flags::hash(name)));
    Some(Aim { item, ammo })
}

/// How far R2 is pulled, 0 to 1000: at or under this, let go.
const PULL_FREE: u32 = 30;
/// A pull seen between these was an analog trigger's: a digital ZR jumps to 1000 and never fires deep.
const PULL_ANALOG: std::ops::RangeInclusive<u32> = 100..=800;
/// Squeezed this far, the Hookshot fires.
const PULL_DEEP: u32 = 950;
/// ZR held at least this long before letting go cancels the aim (a tap is not one).
const CANCEL_AFTER_NS: i64 = 250_000_000;
/// The cancel: ZR and the game's cancel button (B, or X with its Swap Jump Controls on: [`crate::controls`]) held to
/// here, then ZR alone to [`CANCEL_END_NS`], then the player's buttons again.
const CANCEL_PRESS_NS: i64 = 100_000_000;
const CANCEL_END_NS: i64 = 150_000_000;

/// One read of the controller, as [`Assist::apply`] sees it.
#[derive(Debug, Clone, Copy, Default)]
pub struct Read {
    /// When.
    pub now_ns: i64,
    /// The Hookshot or Longshot is on ZR, in play.
    pub hookshot: bool,
    /// R2's pull, 0 to 1000.
    pub pull: u32,
    /// The player holds ZR.
    pub zr: bool,
    /// "Squeeze to fire" is on.
    pub deep_fire: bool,
    /// "Let go to cancel" is on.
    pub cancel: bool,
}

/// What the game is to be given in place of the player's ZR and the game's cancel button.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Give {
    /// The player's own buttons.
    Own,
    /// ZR let go though it is held: the Hookshot fires.
    LetGo,
    /// ZR held though it is let go, and the cancel button pressed: the aim is cancelled.
    CancelPress,
    /// ZR still held, the cancel button let go: the end of the cancel.
    CancelEnd,
}

/// The Hookshot's controls from one read to the next.
#[derive(Debug, Default)]
pub struct Assist {
    analog: bool,
    fired: bool,
    zr: bool,
    zr_since: i64,
    cancel_at: Option<i64>,
}

impl Assist {
    /// What to give the game for this read. Squeeze to fire: past [`PULL_DEEP`] after an analog pull, ZR is let go for
    /// the game until the player lets go of it too. Let go to cancel: ZR held a while, never squeezed to fire, then let
    /// go, becomes ZR held with the game's cancel button pressed.
    pub fn apply(&mut self, r: Read) -> Give {
        let released = self.zr && !r.zr;
        if r.zr && !self.zr {
            self.zr_since = r.now_ns;
            self.cancel_at = None;
        }
        self.zr = r.zr;
        if r.pull <= PULL_FREE {
            self.analog = false;
        } else if PULL_ANALOG.contains(&r.pull) {
            self.analog = true;
        }
        let was_fired = self.fired;
        if !r.zr {
            self.fired = false;
        } else if r.hookshot && r.deep_fire && self.analog && r.pull >= PULL_DEEP {
            self.fired = true;
        }
        if !r.hookshot {
            // (a pause opened after firing: ZR stays let go until the player lets go, or it would be a fresh press)
            self.cancel_at = None;
            return if self.fired { Give::LetGo } else { Give::Own };
        }
        if r.cancel && released && !was_fired && r.now_ns - self.zr_since >= CANCEL_AFTER_NS {
            self.cancel_at = Some(r.now_ns);
        }
        match self.cancel_at.map(|at| r.now_ns - at) {
            Some(dt) if dt < CANCEL_PRESS_NS => return Give::CancelPress,
            Some(dt) if dt < CANCEL_END_NS => return Give::CancelEnd,
            _ => self.cancel_at = None,
        }
        if self.fired { Give::LetGo } else { Give::Own }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_fall_in_life_is_one_hit_and_a_load_is_none() {
        let mut h = Hits::new();
        assert_eq!(h.note(Some(12)), 0);
        assert_eq!(h.note(Some(8)), 1);
        assert_eq!(h.note(Some(12)), 1, "healed");
        assert_eq!(h.note(None), 1);
        assert_eq!(h.note(Some(4)), 1, "another save, loaded");
        assert_eq!(h.note(Some(0)), 1, "the last blow: no pulse");
    }

    fn read_at(ms: i64, pull: u32, zr: bool) -> Read {
        Read { now_ns: ms * 1_000_000, hookshot: true, pull, zr, deep_fire: true, cancel: true }
    }

    #[test]
    fn a_squeeze_past_the_notch_fires_while_held_and_only_for_an_analog_trigger() {
        let mut a = Assist::default();
        assert_eq!(a.apply(read_at(0, 400, true)), Give::Own);
        assert_eq!(a.apply(read_at(10, 1000, true)), Give::LetGo);
        assert_eq!(a.apply(read_at(500, 700, true)), Give::LetGo, "until ZR is let go");
        assert_eq!(a.apply(Read { hookshot: false, ..read_at(550, 700, true) }), Give::LetGo, "a pause meanwhile");
        assert_eq!(a.apply(read_at(600, 0, false)), Give::Own, "it fired: no cancel");
        // a digital trigger jumps to the end
        let mut d = Assist::default();
        assert_eq!(d.apply(read_at(0, 1000, true)), Give::Own);
    }

    #[test]
    fn letting_go_of_a_held_aim_cancels_it_and_a_tap_does_not() {
        let mut a = Assist::default();
        a.apply(read_at(0, 500, true));
        assert_eq!(a.apply(read_at(400, 0, false)), Give::CancelPress);
        assert_eq!(a.apply(read_at(520, 0, false)), Give::CancelEnd);
        assert_eq!(a.apply(read_at(560, 0, false)), Give::Own);
        a.apply(read_at(1000, 500, true));
        assert_eq!(a.apply(read_at(1100, 0, false)), Give::Own, "a tap");
        // another item, or both off: the player's buttons
        let mut o = Assist::default();
        o.apply(Read { hookshot: false, ..read_at(0, 500, true) });
        assert_eq!(o.apply(Read { hookshot: false, ..read_at(400, 0, false) }), Give::Own);
        let mut off = Assist::default();
        off.apply(Read { deep_fire: false, cancel: false, ..read_at(0, 500, true) });
        assert_eq!(off.apply(Read { deep_fire: false, cancel: false, ..read_at(10, 1000, true) }), Give::Own);
        assert_eq!(off.apply(Read { deep_fire: false, cancel: false, ..read_at(400, 0, false) }), Give::Own);
    }

    #[test]
    fn each_item_on_zr_has_its_kind_and_ammunition() {
        assert_eq!(kind(0x04), (Item::Bow, Some(SEEDS)));
        for bow in [0x1e, 0x2e, 0x2f, 0x30] {
            assert_eq!(kind(bow), (Item::Bow, Some(ARROWS)));
        }
        assert_eq!((kind(0x05).0, kind(0x06).0), (Item::AimTool, Item::AimTool));
        assert_eq!((kind(0x07).0, kind(0x0a).0), (Item::Heavy, Item::Spell));
        // the boomerang, an empty slot and an unknown code: nothing
        for other in [0x03, 0xffff_ffff, 0x99] {
            assert_eq!(kind(other), (Item::None, None));
        }
    }
}
