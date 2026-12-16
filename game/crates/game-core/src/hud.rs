//! Gameplay HUD element overrides, applied on the game thread during the HUD frame.
use crate::{layout::menus::minimap as map, locations::Location, mem, menus, session, state};
use game_sites::MainThread;
use guest::{GameFn, call_own_thread};
use std::sync::atomic::{AtomicBool, AtomicU8, Ordering};

pub mod dpad;
pub mod lock_on;

// Toggle HUD collapses the gameplay screen's projection, but the game still traverses its panes.
static TOGGLED_OFF: AtomicBool = AtomicBool::new(false);

/// Flip Toggle HUD and return whether the player has hidden the gameplay HUD.
pub fn toggle_gameplay() -> bool {
    !TOGGLED_OFF.fetch_xor(true, Ordering::Relaxed)
}

/// Restore the player toggle when the widescreen mod stops.
pub fn show_gameplay() {
    TOGGLED_OFF.store(false, Ordering::Relaxed);
}

/// Whether Toggle HUD suppresses the gameplay HUD.
#[must_use]
pub fn player_hidden() -> bool {
    TOGGLED_OFF.load(Ordering::Relaxed)
}

/// A gameplay HUD element that can be controlled independently.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Element {
    /// The small gameplay map, never the pause map.
    Minimap,
    /// The shortcut's picture beside the native D-pad.
    Dpad(dpad::Direction),
    /// The lock-on cursor: the four arrows round the target and its 2D screen ([`lock_on`]).
    LockOn,
}

// The controller publishes its preference. Only the main thread touches screens.
static PREFERENCE: AtomicU8 = AtomicU8::new(0);
static VISIBLE: AtomicBool = AtomicBool::new(false);
static PLAYING: AtomicBool = AtomicBool::new(false);

impl Element {
    /// Apply the player's preference. With no preference, observe the game's own state for the first toggle.
    pub fn preference(self, enabled: bool, shown: Option<bool>) {
        let value = match (enabled, shown) {
            (false, _) => 0,
            (true, None) => 1,
            (true, Some(false)) => 2,
            (true, Some(true)) => 3,
        };
        PREFERENCE.store(value, Ordering::Relaxed);
    }

    /// Whether the element was shown on the last gameplay frame.
    pub fn visible(self) -> bool {
        VISIBLE.load(Ordering::Relaxed)
    }

    /// Whether the gameplay shortcut can take a press.
    pub fn playing(self) -> bool {
        PLAYING.load(Ordering::Relaxed)
    }
}

// MapMenu_00 also serves the pause map. Only the small form (+0x2350) belongs to this shortcut.
fn screen() -> Option<u64> {
    let holder = mem::read_ptr(Location::saves_screenMgrRef.addr(), 0)?;
    let manager = mem::read_ptr(holder, 0)?;
    map::INDEX.read_ptr(manager)?;
    let s = call_own_thread(Location::minimap_find.func()?, &[manager, 0xc333_2ad4]).ok()?;
    (s != 0 && mem::read_ptr(s, 0)? == Location::minimap_class.addr()).then_some(s)
}

/// State of the shared map screen. Owned by the HUD frame service.
#[derive(Default)]
pub struct Hud {
    drawn: Option<(u64, u8)>,
    opened: Option<u64>,
    last_update: Option<i64>,
    closed: u8,
}

fn visibility(
    previous: Option<(u64, u8)>,
    screen: u64,
    current: u8,
    playing: bool,
    desired: Option<u8>,
    write: impl FnOnce(u8) -> bool,
) -> Option<(u64, u8)> {
    let owned = previous.filter(|&(s, original)| s == screen && current == u8::from(original == 0));
    // During a conversation, load or pause, even a restoration would overwrite the game's visibility.
    if !playing {
        return owned;
    }
    let original = owned.map_or(current, |(_, v)| v);
    let target = desired.unwrap_or(original);
    if target == current || !write(target) {
        return owned;
    }
    (target != original).then_some((screen, original))
}

impl Hud {
    /// Apply the newest script request before the saved preference. No screen lookup when idle.
    pub fn frame(&mut self, _main: &MainThread, request: Option<bool>) {
        let preference = PREFERENCE.load(Ordering::Relaxed);
        if preference == 0 && request.is_none() && self.drawn.is_none() && self.opened.is_none() {
            self.closed = 0;
            PLAYING.store(false, Ordering::Relaxed);
            return;
        }
        let mode = request.or(match preference {
            2 => Some(false),
            3 => Some(true),
            _ => None,
        });
        let seen = session::player_seen_ns();
        let frame = seen != self.last_update;
        self.last_update = seen;
        let playing = seen.is_some_and(|t| host_sys::time::now_ns() - t < 100_000_000)
            && !menus::up_now()
            && !session::loading()
            && !state::event_running()
            && !crate::pause::held();
        PLAYING.store(playing, Ordering::Relaxed);
        let Some(s) = screen() else {
            self.drawn = None;
            self.opened = None;
            self.closed = 0;
            return;
        };
        if map::MINI.read(s) != Some(1) {
            // Never restore a byte on the full map or a replacement screen.
            self.drawn = None;
            self.opened = None;
            self.closed = 0;
            return;
        }
        let (Some(visible), Some(request), Some(status)) =
            (map::VISIBLE.read(s), map::REQUEST.read(s), map::STATE.read(s))
        else {
            return;
        };
        let up = request > 0 || (request == 0 && matches!(status, 1 | 2));
        if playing {
            VISIBLE.store(up && visible != 0, Ordering::Relaxed);
        }
        let active = playing && mode.is_some();
        let desired = mode.filter(|_| playing && up).map(u8::from);
        // Remember only a write we made. A change by the game supersedes our override.
        self.drawn = visibility(self.drawn, s, visible, playing, desired, |v| map::VISIBLE.write(s, v));
        if self.opened != Some(s) || !up {
            self.opened = None;
        } else if !active
            && let Some(close) = map::CLOSE.read_ptr(Location::minimap_class.addr())
            && call_own_thread(GameFn(close), &[s, (-4i64) as u64]).is_ok()
        {
            self.opened = None;
        }
        if !playing || mode != Some(true) || request != 0 || status != 0 {
            self.closed = 0;
        } else if frame {
            // Pro leaves the minimap closed. Count distinct updates even on the first hold.
            self.closed += 1;
            if self.closed >= 20 {
                self.closed = 0;
                if let Some(open) = map::OPEN.read_ptr(Location::minimap_class.addr())
                    && map::DIRECT.write(s, 0u8)
                    && call_own_thread(GameFn(open), &[s, 3]).is_ok()
                {
                    self.opened = Some(s);
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::visibility;
    #[test]
    fn restores_only_successful_overrides_on_the_same_screen() {
        for original in [0, 1] {
            let target = 1 - original;
            assert_eq!(visibility(None, 1, target, true, Some(target), |_| panic!()), None);
            assert_eq!(visibility(None, 1, original, true, Some(target), |_| false), None);
            let owned = visibility(None, 1, original, true, Some(target), |v| v == target);
            assert_eq!(owned, Some((1, original)));
            assert_eq!(visibility(owned, 1, target, false, None, |_| panic!()), owned);
            assert_eq!(visibility(owned, 1, original, false, Some(target), |_| panic!()), None);
            assert_eq!(visibility(owned, 2, target, true, None, |_| panic!()), None);
            assert_eq!(visibility(owned, 1, original, true, None, |_| panic!()), None);
            assert_eq!(visibility(owned, 1, target, true, None, |v| v == original), None);
        }
    }
}
