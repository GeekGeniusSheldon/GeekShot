//! An actor's own sounds: the mod API's `actors.sounds` and `actors.playSound`. The layout: [`crate::layout::sounds`].
//!
//! **What an actor can play.** An actor's sound user holds a table of its sound events, each by its key
//! (`Greeting`, a Hylian soldier's voice line), set up from the game's data for that kind of actor. The keys are read
//! from the live table ([`keys`]), on the main thread at the frame's serial point, as the game's own search reads them.
//!
//! **Where it plays.** A play is one of the actors' writes (`crate::actors::writes`, the kind `SOUND`): queued on the
//! main thread with the event's index and the pointer to its key's text (the game's own text, never a mod's string),
//! and made by the site `actors.write` at the entry of the actor's own update, on its own thread, as the game's own
//! actors play their sounds from their updates. There the key is checked again (the same event of the live table) and
//! the game's play by name is called with it ([`play`]): mode 1, the sound user's event alone, heard from the actor.

use std::sync::atomic::{AtomicBool, Ordering};

use crate::actors::ptr;
use crate::call::Caller;
use crate::layout::actors as actor_layout;
use crate::layout::sounds as layout;
use crate::mem;

/// The most events a table may have to be read.
pub const KEYS_MAX: u32 = 4096;
/// The longest key read, in bytes.
pub const KEY_MAX: usize = 127;

/// One of an actor's sound events: where its key's text is (the game's), and its index in the table.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Key {
    /// The pointer to the key's text, as the table holds it.
    pub text: u64,
    /// The event's index in the table.
    pub index: u32,
}

/// The actor's sound object and its sound user, `None` for an actor with none.
#[must_use]
pub fn user_of(actor: u64) -> Option<(u64, u64)> {
    let components = ptr(actor, actor_layout::COMPONENTS)?;
    let object = ptr(components, layout::SOUND_OBJECT)?;
    let user = ptr(object, layout::SOUND_USER)?;
    Some((object, user))
}

/// The user's live table: its events and their count (at most [`KEYS_MAX`]), as the game's search reads them; `None`
/// when it is not set up.
fn table(user: u64) -> Option<(u64, u32)> {
    let tables = ptr(user, layout::USER_TABLES)?;
    let holder = ptr(tables, layout::TABLES_HOLDER)?;
    let live = layout::HOLDER_LIVE.read(holder)?;
    // (an index past the tables is the first one's, as the game's search takes it)
    let i = if live < layout::TABLES { live } else { 0 };
    let t = crate::actors::ptr_at(holder, layout::HOLDER_TABLES + u64::from(i) * 8)?;
    if layout::TABLE_READY.read(t)? != 1 {
        return None;
    }
    let header = ptr(t, layout::TABLE_HEADER)?;
    let count = layout::HEADER_COUNT.read(header)?;
    if count == 0 {
        return Some((0, 0));
    }
    if count > KEYS_MAX {
        return None;
    }
    Some((ptr(t, layout::TABLE_EVENTS)?, count))
}

/// The text of a key at `at`: 1 to [`KEY_MAX`] bytes of printable ASCII (no space), else `None`. Read a page at a
/// time, never past the key's end on its page.
#[must_use]
pub fn read_key(at: u64) -> Option<String> {
    let mut b = [0u8; KEY_MAX + 1];
    // (a page at a time: a key may end just before an unmapped page)
    let first = ((0x1000 - (at & 0xfff)) as usize).min(b.len());
    if !mem::read_bytes(at, 0, &mut b[..first]) {
        return None;
    }
    if first < b.len() && !b[..first].contains(&0) && !mem::read_bytes(at, first as u64, &mut b[first..]) {
        return None;
    }
    let n = b.iter().position(|&c| c == 0)?;
    let s = std::str::from_utf8(&b[..n]).ok()?;
    key_ok(s).then(|| s.to_owned())
}

/// Whether the text at `at` is `name` (a [`key_ok`] one), read only as far as `name` and its end.
fn text_is(at: u64, name: &str) -> bool {
    let n = name.len() + 1;
    let mut want = [0u8; KEY_MAX + 1];
    want[..name.len()].copy_from_slice(name.as_bytes());
    let mut b = [0u8; KEY_MAX + 1];
    // (a page at a time, as read_key: a shorter text may end just before an unmapped page)
    let first = ((0x1000 - (at & 0xfff)) as usize).min(n);
    if !mem::read_bytes(at, 0, &mut b[..first]) || b[..first] != want[..first] {
        return false;
    }
    first == n || (mem::read_bytes(at, first as u64, &mut b[first..n]) && b[first..n] == want[first..n])
}

/// Whether `s` can be a key: 1 to [`KEY_MAX`] bytes of printable ASCII, no space.
#[must_use]
pub fn key_ok(s: &str) -> bool {
    (1..=KEY_MAX).contains(&s.len()) && s.bytes().all(|c| c.is_ascii_graphic())
}

/// The pointer to the key's text of the event at `index` of the events at `events`: the index and the field an offset
/// of their own, so a bad table's pointer is refused by the read, never summed past the address space first.
fn event_key(events: u64, index: u32) -> Option<u64> {
    mem::read_ptr(events, u64::from(index) * layout::EVENT_SIZE + layout::EVENT_KEY.offset())
}

/// The events of the actor's live table, each with its key's text: `None` when the actor has no sound user or its
/// table is not set up; an event whose key cannot be read is left out.
fn events(actor: u64) -> Option<Vec<(Key, String)>> {
    let (_, user) = user_of(actor)?;
    let (events, count) = table(user)?;
    let mut out = Vec::with_capacity(count as usize);
    for index in 0..count {
        let Some(text) = event_key(events, index) else { continue };
        if let Some(s) = read_key(text) {
            out.push((Key { text, index }, s));
        }
    }
    Some(out)
}

/// The keys of the actor's sound events, in the table's order: `None` when the actor has no sound user or its table is
/// not set up (empty: a table with no events). Main thread, at the serial point.
#[must_use]
pub fn keys(actor: u64) -> Option<Vec<String>> {
    Some(events(actor)?.into_iter().map(|(_, s)| s).collect())
}

/// What a search of the actor's live table for a key found ([`find`]).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Found {
    /// The first event whose text is the key.
    Key(Key),
    /// A table with events, none of them the key.
    NotIn,
    /// No events to search: no sound user, a table not set up, one with none, or one none of whose events can be read
    /// (as [`keys`] has none for it).
    NoEvents,
}

/// The actor's event of that key: one pass over its live table, each event's text compared in place, nothing copied.
/// A name that cannot be a key is no event's ([`Found::NotIn`], for a table with events to read).
#[must_use]
pub fn find(actor: u64, name: &str) -> Found {
    let Some((_, user)) = user_of(actor) else { return Found::NoEvents };
    let Some((events, count)) = table(user) else { return Found::NoEvents };
    let ok = key_ok(name);
    let mut read = false;
    for index in 0..count {
        let Some(text) = event_key(events, index) else { continue };
        read = true;
        if !ok {
            break;
        }
        if text_is(text, name) {
            return Found::Key(Key { text, index });
        }
    }
    if read { Found::NotIn } else { Found::NoEvents }
}

/// The actor's event of that key, `None` when it has none ([`find`]).
#[must_use]
pub fn key(actor: u64, name: &str) -> Option<Key> {
    match find(actor, name) {
        Found::Key(k) => Some(k),
        Found::NotIn | Found::NoEvents => None,
    }
}

/// The actor's sound object when `key` is still its live table's event at its index (the same text pointer), the
/// check a play makes at the site.
#[must_use]
pub fn live(actor: u64, key: Key) -> Option<u64> {
    if key.text == 0 {
        return None;
    }
    let (object, user) = user_of(actor)?;
    let (events, count) = table(user)?;
    if key.index >= count {
        return None;
    }
    (event_key(events, key.index)? == key.text).then_some(object)
}

/// Whether a failed play was logged (once a session).
static TOLD_FAILED: AtomicBool = AtomicBool::new(false);

/// The site `actors.write`'s play (from the actor's own update, on its thread): the event `key` names is still the
/// live table's at its index ([`live`]), then played by the game's play by name, heard from the actor. Whether it was
/// played. The 16-byte result the call writes (x8) is put in the frame below the thread's stack, the key's cell beside
/// it.
pub fn play(g: &mut impl Caller, actor: u64, key: Key) -> bool {
    let Some(object) = live(actor, key) else { return false };
    let Some(sp) = g.stack_pointer() else { return false };
    let Some(frame) = sp.checked_sub(layout::PLAY_FRAME).map(|a| a & !0xf) else { return false };
    let (cell, out) = (frame + layout::PLAY_CELL, frame + layout::PLAY_RESULT);
    if !mem::write::<u64>(cell, 0, key.text) || !mem::write_bytes(out, 0, &[0u8; layout::PLAY_RESULT_SIZE]) {
        return false;
    }
    match crate::call::actors::sound_play(g, object, cell, out, frame) {
        Ok(()) => true,
        Err(e) => {
            if !TOLD_FAILED.swap(true, Ordering::Relaxed) {
                host_sys::log::warn(&format!("actors: a sound was not played (said once): {e}"));
            }
            false
        }
    }
}

/// A fake game's actor's sound user with these keys (the feature `fake`, `Longshot.exe mod test`'s game): the chain
/// from its components to a set-up table, laid out at `at` (at least [`fake_size`] bytes, mapped), the keys' texts
/// after the events. False when they do not fit, or a key is not one.
#[cfg(any(test, feature = "fake"))]
pub fn fake_user(components: u64, at: u64, keys: &[String]) -> bool {
    if !fake_keys_ok(keys) {
        return false;
    }
    // (object, user, its tables' link, the holder, the table, the header, then the events and the texts)
    let (object, user, tables, holder, table, header) =
        (at, at + 0x100, at + 0x200, at + 0x300, at + 0x400, at + 0x500);
    let events = at + 0x600;
    let mut text = events + keys.len() as u64 * layout::EVENT_SIZE;
    let mut ok = mem::write::<u64>(components, layout::SOUND_OBJECT.offset(), object)
        && mem::write::<u64>(object, layout::SOUND_USER.offset(), user)
        && mem::write::<u64>(user, layout::USER_TABLES.offset(), tables)
        && mem::write::<u64>(tables, layout::TABLES_HOLDER.offset(), holder)
        && mem::write::<u32>(holder, layout::HOLDER_LIVE.offset(), 1)
        && mem::write::<u64>(holder, layout::HOLDER_TABLES + 8, table)
        && mem::write::<u8>(table, layout::TABLE_READY.offset(), 1)
        && mem::write::<u64>(table, layout::TABLE_HEADER.offset(), header)
        && mem::write::<u32>(header, layout::HEADER_COUNT.offset(), keys.len() as u32)
        && mem::write::<u64>(table, layout::TABLE_EVENTS.offset(), events);
    for (i, k) in keys.iter().enumerate() {
        let mut b = k.as_bytes().to_vec();
        b.push(0);
        ok = ok
            && mem::write::<u64>(events + i as u64 * layout::EVENT_SIZE, layout::EVENT_KEY.offset(), text)
            && mem::write_bytes(text, 0, &b);
        text += b.len() as u64;
    }
    ok
}

/// Whether [`fake_user`] takes these keys: at most [`KEYS_MAX`], each a [`key_ok`] one.
#[cfg(any(test, feature = "fake"))]
#[must_use]
pub fn fake_keys_ok(keys: &[String]) -> bool {
    keys.len() <= KEYS_MAX as usize && keys.iter().all(|k| key_ok(k))
}

/// The bytes [`fake_user`] lays out for these keys.
#[cfg(any(test, feature = "fake"))]
#[must_use]
pub fn fake_size(keys: &[String]) -> u64 {
    0x600 + keys.len() as u64 * layout::EVENT_SIZE + keys.iter().map(|k| k.len() as u64 + 1).sum::<u64>()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::locations::Location;
    use crate::locations::fake as locations;
    use host_sys::call::CallResult;
    use host_sys::fake;

    const ACTOR: u64 = 0x8100_0000;
    const COMPONENTS: u64 = 0x8100_1000;
    const SOUNDS: u64 = 0x8110_0000;
    const PLAY: u64 = 0x8200_0000;

    fn actor_with(keys: &[&str]) {
        fake::reset();
        locations::reset();
        fake::map(ACTOR, 0x2000);
        fake::map(SOUNDS, 0x1_0000);
        assert!(mem::write::<u64>(ACTOR, actor_layout::COMPONENTS.offset(), COMPONENTS));
        let keys: Vec<String> = keys.iter().map(|s| (*s).to_owned()).collect();
        assert!(fake_size(&keys) <= 0x1_0000);
        assert!(fake_user(COMPONENTS, SOUNDS, &keys));
    }

    #[test]
    fn the_keys_are_the_live_tables_in_its_order() {
        actor_with(&["Attention_00", "Notice_00", "Happy_00"]);
        assert_eq!(keys(ACTOR).unwrap(), ["Attention_00", "Notice_00", "Happy_00"]);
        assert_eq!(key(ACTOR, "Notice_00").map(|k| k.index), Some(1));
        assert_eq!(key(ACTOR, "Nope"), None);
        assert_eq!(key(ACTOR, "with space"), None);
        // (a table not set up yet, or no sound user: nothing to read)
        assert!(mem::write::<u8>(SOUNDS + 0x400, layout::TABLE_READY.offset(), 0));
        assert_eq!(keys(ACTOR), None);
        assert!(mem::write::<u64>(COMPONENTS, layout::SOUND_OBJECT.offset(), 0));
        assert_eq!(keys(ACTOR), None);
    }

    #[test]
    fn a_key_that_is_no_key_is_left_out() {
        actor_with(&["Ok_00", "Bad_00"]);
        // (the second key's text made a space: not a key)
        let k = key(ACTOR, "Bad_00").unwrap();
        assert!(mem::write_bytes(k.text, 3, b" "));
        assert_eq!(keys(ACTOR).unwrap(), ["Ok_00"]);
    }

    #[test]
    fn the_live_table_is_the_holders_index_and_past_the_tables_the_first() {
        actor_with(&["Attention_00"]);
        // (the table in slot 1; slot 0 empty)
        let holder = SOUNDS + 0x300;
        assert!(mem::write::<u32>(holder, layout::HOLDER_LIVE.offset(), 0));
        assert_eq!(keys(ACTOR), None, "slot 0 has no table");
        // (slot 0 the same table: 2 and up is the first)
        let t = mem::read_ptr(holder, layout::HOLDER_TABLES + 8).unwrap();
        assert!(mem::write::<u64>(holder, layout::HOLDER_TABLES, t));
        assert!(mem::write::<u32>(holder, layout::HOLDER_LIVE.offset(), 7));
        assert_eq!(keys(ACTOR).unwrap(), ["Attention_00"]);
        // (a table with no events: empty, and no key in it)
        assert!(mem::write::<u32>(SOUNDS + 0x500, layout::HEADER_COUNT.offset(), 0));
        assert_eq!(keys(ACTOR).unwrap(), Vec::<String>::new());
        assert_eq!(key(ACTOR, "Attention_00"), None);
    }

    #[test]
    fn a_search_says_whether_the_table_has_events_without_copying_them() {
        actor_with(&["Notice_00", "Happy_00"]);
        let Found::Key(k) = find(ACTOR, "Happy_00") else { panic!("found") };
        assert_eq!((k.index, read_key(k.text).as_deref()), (1, Some("Happy_00")), "its index and the table's own text");
        assert_eq!(find(ACTOR, "Nope"), Found::NotIn);
        assert_eq!(find(ACTOR, "with space"), Found::NotIn);
        assert!(mem::write::<u32>(SOUNDS + 0x500, layout::HEADER_COUNT.offset(), 0));
        assert_eq!(find(ACTOR, "Happy_00"), Found::NoEvents, "a table with none");
        assert!(mem::write::<u64>(COMPONENTS, layout::SOUND_OBJECT.offset(), 0));
        assert_eq!(find(ACTOR, "Happy_00"), Found::NoEvents, "no sound user");
    }

    #[test]
    fn an_events_pointer_at_the_top_of_the_address_space_is_refused_not_summed() {
        actor_with(&["Attention_00", "Notice_00"]);
        let k = key(ACTOR, "Notice_00").unwrap();
        assert_eq!(k.index, 1, "an index whose slot lies past the top");
        // (an aligned pointer, so the table takes it: its first event's slot is the last 16 bytes of the space)
        assert!(mem::write::<u64>(SOUNDS + 0x400, layout::TABLE_EVENTS.offset(), u64::MAX - 0xf));
        assert_eq!(keys(ACTOR).unwrap(), Vec::<String>::new());
        assert_eq!(find(ACTOR, "Notice_00"), Found::NoEvents, "no event read: as keys has none");
        assert_eq!(live(ACTOR, k), None);
        // (an index past the count is refused before its slot is read)
        assert!(mem::write::<u64>(SOUNDS + 0x400, layout::TABLE_EVENTS.offset(), SOUNDS + 0x600));
        assert_eq!(live(ACTOR, Key { index: u32::MAX, ..k }), None);
        assert_eq!(live(ACTOR, k), Some(SOUNDS));
    }

    #[test]
    fn a_key_is_only_its_whole_text() {
        actor_with(&["Notice_00", "Notice_001"]);
        assert_eq!(key(ACTOR, "Notice_00").map(|k| k.index), Some(0));
        assert_eq!(key(ACTOR, "Notice_001").map(|k| k.index), Some(1));
        assert_eq!(key(ACTOR, "Notice_0"), None);
    }

    const STACK: u64 = 0x8300_8000;

    /// A caller that records each call's options and arguments, and answers as the game's play by name.
    #[derive(Default)]
    struct Recording {
        calls: Vec<(guest::GameFn, guest::CallOpts, Vec<u64>, Option<u64>)>,
    }

    impl Caller for Recording {
        fn call_with(
            &mut self,
            f: guest::GameFn,
            opts: guest::CallOpts,
            args: &[u64],
        ) -> Result<CallResult, guest::CallError> {
            self.calls.push((f, opts, args.to_vec(), mem::read_ptr(args[1], 0)));
            Ok(CallResult::default())
        }

        fn stack_pointer(&self) -> Option<u64> {
            Some(STACK)
        }
    }

    #[test]
    fn a_play_calls_the_play_by_name_with_the_games_own_key_in_mode_one() {
        actor_with(&["Attention_00", "Notice_00"]);
        fake::map(STACK - 0x1_0000, 0x1_0000);
        fake::add_function(PLAY, |_| CallResult::default());
        locations::set(Location::actors_soundPlay, PLAY);
        let k = key(ACTOR, "Notice_00").unwrap();
        let mut g = Recording::default();
        assert!(play(&mut g, ACTOR, k));
        let frame = (STACK - layout::PLAY_FRAME) & !0xf;
        let [(f, opts, args, cell)] = &g.calls[..] else { panic!("one call: {:?}", g.calls.len()) };
        assert_eq!(f.0, PLAY);
        assert_eq!(args[..], [SOUNDS, frame + layout::PLAY_CELL, layout::PLAY_SOUND_MODE]);
        assert_eq!(*cell, Some(k.text), "the cell holds the table's own key text");
        // (the 16-byte result in x8: in the frame, below the stack, clear of the cell)
        assert_eq!(opts.x8, Some(frame + layout::PLAY_RESULT));
        assert_eq!(opts.sp, frame);
        assert_eq!(opts.lr, None);
        // (the table changed under the key: its index holds another key now, and nothing is played)
        assert!(!play(&mut g, ACTOR, Key { index: 0, ..k }));
        assert!(!play(&mut g, ACTOR, Key { index: 9, ..k }));
        assert_eq!(g.calls.len(), 1);
    }
}
