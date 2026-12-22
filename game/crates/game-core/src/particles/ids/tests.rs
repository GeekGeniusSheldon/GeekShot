use host_sys::fake;

use super::super::{MainThread, intern};
use super::*;

/// A stand-in particle system in fake guest memory, laid out as build e0f3ccfa's: resource numbers mapped to entries,
/// each entry's emitter sets' names.
struct System {
    at: u64,
    next: u64,
}

const MEM: u64 = 0x5000_0000;

impl System {
    /// `resources[n]`: resource number `n`'s set names, `None` for a number with no registered resource.
    fn new(resources: &[Option<&[&str]>]) -> System {
        fake::map(MEM, 0x10_0000);
        let mut s = System { at: MEM, next: MEM + 0x1000 };
        let entries = s.room(ENTRY_SIZE * resources.len() as u64);
        let map = s.room(4 * resources.len() as u64);
        fake::write(s.at + SYS_COUNT, &(resources.len() as u32).to_le_bytes());
        fake::write(s.at + SYS_ENTRIES, &entries.to_le_bytes());
        fake::write(s.at + SYS_MAP, &map.to_le_bytes());
        for (n, names) in resources.iter().enumerate() {
            // (the entries in the other order from the numbers: the map is what links them)
            let index = (resources.len() - 1 - n) as u32;
            fake::write(map + 4 * n as u64, &index.to_le_bytes());
            let e = entries + u64::from(index) * ENTRY_SIZE;
            s.fill(e, names.unwrap_or(&[]), names.is_some());
        }
        s
    }

    fn room(&mut self, n: u64) -> u64 {
        let at = self.next;
        self.next += n.next_multiple_of(16);
        at
    }

    fn fill(&mut self, e: u64, names: &[&str], registered: bool) {
        let recs = self.room(16 * names.len() as u64 + 16);
        for (i, name) in names.iter().enumerate() {
            // (the game's texts are not NUL-ended: the record's length is the length)
            let text = self.room(name.len() as u64 + 8);
            fake::write(text, format!("{name}~~~~").as_bytes());
            fake::write(recs + 16 * i as u64, &text.to_le_bytes());
            fake::write(recs + 16 * i as u64 + 8, &(name.len() as u64).to_le_bytes());
        }
        if registered {
            let serial = fake::read(self.at + SYS_SERIAL, 4);
            let next = u32::from_le_bytes(serial.clone().try_into().expect("4")) + 1;
            fake::write(self.at + SYS_SERIAL, &next.to_le_bytes());
            fake::write(e + ENTRY_SERIAL, &serial);
        }
        fake::write(e + ENTRY_SETS, &(names.len() as u32).to_le_bytes());
        fake::write(e + ENTRY_FLAGS, &[u8::from(registered)]);
        fake::write(e + ENTRY_NAMES, &recs.to_le_bytes());
        fake::write(e + ENTRY_NAME_COUNT, &(names.len() as u32).to_le_bytes());
    }

    /// Resource number `n`'s entry.
    fn entry(&self, n: u32) -> u64 {
        let word = |at: u64| u64::from_le_bytes(fake::read(at, 8).try_into().expect("8 bytes"));
        let index =
            u32::from_le_bytes(fake::read(word(self.at + SYS_MAP) + 4 * u64::from(n), 4).try_into().expect("4"));
        word(self.at + SYS_ENTRIES) + u64::from(index) * ENTRY_SIZE
    }
}

const fn pair(resource: u32, set: u32) -> u32 {
    resource | set << 16
}

#[test]
fn a_replacement_s_pair_is_found_kept_and_checked_at_every_play() {
    fake::reset();
    let main = MainThread::for_tests();
    let mut sys = System::new(&[Some(&["Cmn_Dust", "Cmn_Spark"]), None, Some(&["Enm_Smoke", "Fire_Big", "Cmn_Spark"])]);
    let fire = intern(&main, "Fire_Big").expect("kept");
    let spark = intern(&main, "Cmn_Spark").expect("kept");
    let gone = intern(&main, "Not_Loaded_Here").expect("kept");
    let own = pair(7, 3);

    assert_eq!(site_id(fire, sys.at, 7, 3), pair(2, 1), "the set of that name, in resource 2");
    assert_eq!(site_id(spark, sys.at, 7, 3), pair(0, 1), "the lowest resource number first, as the game's resolver");
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(2, 1), "again: the pair kept");
    assert_eq!(unplayed(fire), 0);

    // (resource 2 unloaded, and its number given to another resource: the kept pair is checked by name, so the set
    //  of the same number is not made; the name is looked for again)
    let e2 = sys.entry(2);
    sys.fill(e2, &["Other_A", "Other_B"], true);
    assert_eq!(site_id(fire, sys.at, 7, 3), own, "not loaded now: the game's own pair");
    assert_eq!(unplayed(fire), 1);
    assert_eq!(site_id(fire, sys.at, 7, 3), own, "nothing registered since: not looked for again");
    assert_eq!(unplayed(fire), 2);
    // (loaded again, under the number 1 this time: found at the next play, no frame waited)
    let e1 = sys.entry(1);
    sys.fill(e1, &["Fire_Big", "Cmn_Spark"], true);
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(1, 0), "found under its new number");
    assert_eq!(unplayed(fire), 2, "not one play missed since");

    // (a name no resource has: the game's pair, every play counted)
    assert_eq!(site_id(gone, sys.at, 4, 0), pair(4, 0));
    assert_eq!(site_id(gone, sys.at, 4, 0), pair(4, 0));
    assert_eq!(unplayed(gone), 2);

    // (a resource unregistered: its sets are none)
    fake::write(sys.entry(0) + ENTRY_FLAGS, &[0]);
    for _ in 0..RETRY_TICKS {
        tick();
    }
    assert_eq!(site_id(spark, sys.at, 7, 3), pair(1, 1), "the next resource that has it");
}

/// The game raises the serial before it sets the entry's flag: a look in between keeps its miss under the new serial, so
/// the frames alone end it.
#[test]
fn a_look_during_a_registration_is_made_again_after_the_frames() {
    fake::reset();
    let main = MainThread::for_tests();
    let mut sys = System::new(&[Some(&["Cmn_Dust"]), None]);
    let fire = intern(&main, "Fire_Big").expect("kept");
    let e1 = sys.entry(1);
    sys.fill(e1, &["Fire_Big"], true);
    fake::write(e1 + ENTRY_FLAGS, &[0]);
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(7, 3), "its flag not set yet");
    fake::write(e1 + ENTRY_FLAGS, &[1]);
    for _ in 1..RETRY_TICKS {
        tick();
    }
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(7, 3), "before the frames are over");
    tick();
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(1, 0));
    assert_eq!(unplayed(fire), 2);
}

/// A kept pair is good for the registration it was found in alone, and its check reads nothing an unload frees.
#[test]
fn a_kept_pair_ends_with_its_registration() {
    fake::reset();
    let main = MainThread::for_tests();
    let mut sys = System::new(&[Some(&["Cmn_Dust", "Fire_Big"])]);
    let fire = intern(&main, "Fire_Big").expect("kept");
    let e0 = sys.entry(0);
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(0, 1));
    // (its names' memory given back: the check does not follow the pointer)
    let names = fake::read(e0 + ENTRY_NAMES, 8);
    fake::write(e0 + ENTRY_NAMES, &0x7000_0000u64.to_le_bytes());
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(0, 1), "kept, no name read");
    // (another registration under the same number: looked for again, its names not to be read, then others)
    fake::write(e0 + ENTRY_SERIAL, &99u32.to_le_bytes());
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(7, 3), "names that cannot be read are none");
    fake::write(e0 + ENTRY_NAMES, &names);
    sys.fill(e0, &["Fire_Big", "Cmn_Dust"], true);
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(0, 0), "the new registration's set");
    fake::write(e0 + ENTRY_FLAGS, &[0]);
    assert_eq!(site_id(fire, sys.at, 7, 3), pair(7, 3), "unregistered");
}

#[test]
fn only_the_pool_s_names_are_answered() {
    fake::reset();
    let main = MainThread::for_tests();
    let sys = System::new(&[Some(&["Fire_Big"])]);
    let fire = intern(&main, "Fire_Big").expect("kept");
    let hidden = intern(&main, super::super::HIDDEN).expect("kept");
    assert_eq!(site_id(fire + 1, sys.at, 5, 6), pair(5, 6), "not a name's start");
    assert_eq!(site_id(hidden + SLOT * SLOTS as u64, sys.at, 5, 6), pair(5, 6), "past the pool");
    assert_eq!(site_id(0x1234, sys.at, 5, 6), pair(5, 6), "a game's name");
    assert_eq!(site_id(hidden, sys.at, 5, 6), pair(5, 6), "the empty text has no pair");
    assert_eq!(site_id(fire, sys.at, 5, 6), pair(0, 0));
    let other = intern(&main, "Fire_Small").expect("kept");
    assert_eq!(site_id(other, 0x7000_0000, 5, 6), pair(5, 6), "no system to read");
    assert_eq!(BASE.load(Ordering::Relaxed), hidden, "the pool begins with the empty text");
}

#[test]
fn a_set_past_the_ones_the_make_takes_is_not_answered() {
    fake::reset();
    let main = MainThread::for_tests();
    let sys = System::new(&[Some(&["A_One", "A_Two"])]);
    // (the make takes one set of the two named)
    fake::write(sys.entry(0) + ENTRY_SETS, &1u32.to_le_bytes());
    let two = intern(&main, "A_Two").expect("kept");
    assert_eq!(site_id(two, sys.at, 3, 3), pair(3, 3));
    let one = intern(&main, "A_One").expect("kept");
    assert_eq!(site_id(one, sys.at, 3, 3), pair(0, 0));
}
