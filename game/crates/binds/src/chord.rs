//! A controller chord: one input or several held together, by the controller's own buttons (`HOS_PAD_*` positions),
//! whatever the game's controls are bound to. A mod's keybind setting keeps one as text (its `pad`), the Insert menu's
//! capture writes one, and `input.action` matches one against the controllers' inputs (`hos_pad_raw`).
//!
//! The text is names joined with `+`, in any case: `"l+r"`, `"minus+rs"`, `"home"`. `a`, `b`, `x` and `y` are the
//! inputs the game's A, B, X and Y are on now ([`Faces`]), so `"y"` is the button that is the game's Y whichever way
//! the Layout preset lays the face buttons out; every other name is that button of the controller, never a control
//! moved onto it (Sprint takes the left stick's press from LS: `"ls+rs"` is still the two sticks' presses).

/// The inputs a chord may hold (`hos_pad_raw`'s bits): the buttons, the triggers and the paddles (`HOS_PAD_N`), and a
/// DualShock 4's or DualSense's touchpad click; not the sticks' ways (the menu's moves).
pub const INPUTS: u32 = ((1 << 21) - 1) | (1 << TOUCHPAD);

/// The right stick's four ways (`HOS_PAD_RS_*`), which only the ocarina's notes take (`super::pad_takes`): never in a
/// chord, only in a note's one input ([`NOTE_INPUTS`]).
pub const WAYS: u32 = 0xF << crate::pad::RS_UP;

/// The inputs an ocarina note's one input may be: [`INPUTS`] and the right stick's ways.
pub const NOTE_INPUTS: u32 = INPUTS | WAYS;

/// The inputs each of the game's A, B, X and Y is on now, both its slots (a bit a `HOS_PAD_*`, 0 none): what `a`, `b`,
/// `x` and `y` name, any one of them (a paddle the player made a second Y fires a chord's `y` too).
pub type Faces = [u32; 4];

/// The faces of the Switch's own layout (the bindings' defaults): A on the right, B at the bottom, X at the top, Y on
/// the left.
pub const NINTENDO_FACES: Faces = [1 << EAST, 1 << SOUTH, 1 << NORTH, 1 << WEST];

/// A chord resolved against the faces now: the inputs it holds all of (`all`), and for each face letter it names with
/// more than one input, those inputs, any one of which counts (`any`: sorted, 0s last, so two chords that fire alike
/// compare equal: `a+r` and `east+r` under the Nintendo layout).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub struct Chord {
    /// Held, every one.
    pub all: u32,
    /// Held, one of each mask (0: none).
    pub any: [u32; 4],
}

impl Chord {
    /// No input: never held.
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.all == 0 && self.any[0] == 0
    }

    /// Whether the inputs `raw` (`hos_pad_raw`'s bits) hold it.
    #[must_use]
    pub fn held(&self, raw: u32) -> bool {
        !self.is_empty() && raw & self.all == self.all && self.any.iter().all(|&m| m == 0 || raw & m != 0)
    }

    /// Every input it may hold: its own and each face's.
    #[must_use]
    pub fn inputs(&self) -> u32 {
        self.any.iter().fold(self.all, |all, m| all | m)
    }

    /// The chord with the inputs `reserved` (another's, the Insert menu's button) taken out of its faces' alternatives;
    /// `None` when it needs one of them: one it always holds, or a face left with no other input.
    #[must_use]
    pub fn without(&self, reserved: u32) -> Option<Chord> {
        if self.all & reserved != 0 {
            return None;
        }
        if self.any.iter().all(|&m| m & reserved == 0) {
            return Some(*self); // (the common case, every frame: nothing to take out)
        }
        let mut groups = self.any;
        for m in groups.iter_mut().filter(|m| **m != 0) {
            *m &= !reserved;
            if *m == 0 {
                return None;
            }
        }
        Some(Chord::of(self.all, groups))
    }

    /// The chord of the inputs `all` and the faces' alternatives `groups` (0: none): a face of one input held as the
    /// others are, one the chord holds already by them, the rest sorted (so two that fire alike compare equal).
    fn of(mut all: u32, groups: [u32; 4]) -> Chord {
        for m in groups {
            if m.count_ones() == 1 {
                all |= m;
            }
        }
        let mut any = [0; 4];
        let mut n = 0;
        for m in groups {
            if m.count_ones() > 1 && all & m == 0 && !any[..n].contains(&m) {
                any[n] = m;
                n += 1;
            }
        }
        any[..n].sort_unstable_by(|a, b| b.cmp(a));
        Chord { all, any }
    }

    /// The inputs of `raw` that hold it now (its own, and of each face's those down): what its consume keeps from the
    /// game.
    #[must_use]
    pub fn pressing(&self, raw: u32) -> u32 {
        if self.held(raw) { self.all | (raw & self.inputs()) } else { 0 }
    }
}

const SOUTH: i32 = 0;
const EAST: i32 = 1;
const WEST: i32 = 2;
const NORTH: i32 = 3;
const TOUCHPAD: i32 = 31;

/// The face letters, in [`Faces`]' order.
const FACE_NAMES: [&str; 4] = ["a", "b", "x", "y"];

/// Every other input by its name, in the order a chord's text lists them: the shoulders and triggers, Plus and Minus,
/// the sticks' presses, the D-pad, then what a Switch controller has not (Home, the back paddles, the touchpad) and,
/// last, a face button no game control is on.
const NAMED: [(&str, i32); 22] = [
    ("l", 9),
    ("r", 10),
    ("zl", 15),
    ("zr", 16),
    ("plus", 6),
    ("minus", 4),
    ("ls", 7),
    ("rs", 8),
    ("dpadLeft", 13),
    ("dpadUp", 11),
    ("dpadRight", 14),
    ("dpadDown", 12),
    ("home", 5),
    ("gl", 18),
    ("gr", 17),
    ("gl2", 20),
    ("gr2", 19),
    ("touchpad", TOUCHPAD),
    ("south", SOUTH),
    ("east", EAST),
    ("west", WEST),
    ("north", NORTH),
];

/// The right stick's ways by name ([`WAYS`]: up, down, left, right), read and written only where they are inputs
/// ([`NOTE_INPUTS`]).
const WAY_NAMED: [(&str, i32); 4] = [
    ("rsUp", crate::pad::RS_UP),
    ("rsDown", crate::pad::RS_DOWN),
    ("rsLeft", crate::pad::RS_LEFT),
    ("rsRight", crate::pad::RS_RIGHT),
];

/// Other names a chord's text may use for an input (the Mods tab's before #4000: `Up`, `LStick`).
const ALIASES: [(&str, &str); 6] = [
    ("lstick", "ls"),
    ("rstick", "rs"),
    ("up", "dpadUp"),
    ("down", "dpadDown"),
    ("left", "dpadLeft"),
    ("right", "dpadRight"),
];

/// One part of a chord's text as its canonical name (`"LStick"` is `ls`, `"A"` is `a`), `None` when it names no input
/// (the right stick's ways only with `ways`).
fn canonical(part: &str, ways: bool) -> Option<&'static str> {
    let part = part.trim();
    let alias = ALIASES.iter().find(|(a, _)| a.eq_ignore_ascii_case(part)).map(|(_, n)| *n);
    let way_names = if ways { &WAY_NAMED[..] } else { &[] };
    FACE_NAMES
        .iter()
        .copied()
        .chain(NAMED.iter().chain(way_names).map(|(n, _)| *n))
        .find(|n| n.eq_ignore_ascii_case(alias.unwrap_or(part)))
}

/// A chord's text as its canonical names, sorted and each once (`"l+rs"` and `"RS + L"` are one chord), `None` when a
/// part names no input or there is none. Faces stay letters: two chords alike here are alike under any layout.
#[must_use]
pub fn normal(text: &str) -> Option<Vec<&'static str>> {
    normal_of(text, false)
}

fn normal_of(text: &str, ways: bool) -> Option<Vec<&'static str>> {
    let mut names = text.split('+').map(|p| canonical(p, ways)).collect::<Option<Vec<_>>>()?;
    names.sort_unstable();
    names.dedup();
    (!names.is_empty()).then_some(names)
}

/// Whether the text is a chord: one input's name or several joined with `+`.
#[must_use]
pub fn valid(text: &str) -> bool {
    normal(text).is_some()
}

/// A chord resolved with the game's faces where they are now (a face letter: any of its inputs; one of a single input
/// is held as the others are); `None` when it is no chord, or names a face the game has on no input (such a chord can
/// never be held).
#[must_use]
pub fn parse(text: &str, faces: Faces) -> Option<Chord> {
    parse_of(text, faces, INPUTS)
}

/// [`parse`] over the inputs `inputs` ([`INPUTS`], or [`NOTE_INPUTS`] for an ocarina note's one input).
#[must_use]
pub fn parse_of(text: &str, faces: Faces, inputs: u32) -> Option<Chord> {
    let mut all = 0;
    let mut groups = [0; 4];
    for name in normal_of(text, inputs & WAYS != 0)? {
        match FACE_NAMES.iter().position(|f| *f == name) {
            Some(i) => match faces[i] & INPUTS {
                0 => return None,
                m => groups[i] = m,
            },
            None => {
                all |= NAMED.iter().chain(&WAY_NAMED).find(|(n, _)| *n == name).and_then(|(_, at)| bit(*at, inputs))?
            }
        }
    }
    Some(Chord::of(all, groups))
}

/// A chord's inputs as its text, what the capture writes: a face button (`south`, `east`, `west`, `north`) by the
/// letter of the game's face on it (A, B, X, Y order), every other input by its own name in [`NAMED`]'s order, a
/// shoulder or a paddle the game's A is on too (so `l` stays the shoulder when A moves again). A face button whose
/// game face is on two face buttons is its own position (`east`): the letter would name either, and a Longshot
/// shortcut's chord, one mask of inputs, would take the other. Bits past [`INPUTS`] are left out; `""` for none.
#[must_use]
pub fn name(mask: u32, faces: Faces) -> String {
    name_of(mask, faces, INPUTS)
}

/// [`name`] over the inputs `inputs` ([`INPUTS`], or [`NOTE_INPUTS`] for an ocarina note's one input: the right
/// stick's ways by [`WAY_NAMED`]'s names).
#[must_use]
pub fn name_of(mask: u32, faces: Faces, inputs: u32) -> String {
    let mask = mask & inputs;
    let positions = [SOUTH, EAST, WEST, NORTH].iter().fold(0, |all, &p| all | 1u32 << p);
    let mut left = mask;
    let mut names = Vec::new();
    for (i, m) in faces.iter().enumerate() {
        let b = left & positions & m;
        if b != 0 && (positions & m).count_ones() == 1 {
            names.push(FACE_NAMES[i]);
            left &= !b;
        }
    }
    for (n, at) in NAMED.iter().chain(&WAY_NAMED) {
        if bit(*at, inputs).is_some_and(|b| left & b != 0) {
            names.push(*n);
        }
    }
    names.join("+")
}

/// The bit of a `HOS_PAD_*` input among `inputs`, `None` for -1 or another input.
fn bit(at: i32, inputs: u32) -> Option<u32> {
    u32::try_from(at).ok().filter(|&a| a < 32).map(|a| 1u32 << a).filter(|b| inputs & b != 0)
}

#[cfg(test)]
mod tests {
    use super::*;

    const XBOX_FACES: Faces = [1 << SOUTH, 1 << EAST, 1 << WEST, 1 << NORTH];
    const NONE: Faces = [0; 4];

    fn all(mask: u32) -> Option<Chord> {
        Some(Chord { all: mask, any: [0; 4] })
    }

    #[test]
    fn names_read_in_any_case_and_by_their_old_names() {
        assert_eq!(normal("l+rs"), normal("RS + L"));
        assert_eq!(normal("LStick+Up"), normal("ls+dpadUp"));
        assert_eq!(normal("l+l"), Some(vec!["l"]));
        for bad in ["", "l+", "+", "q", "F2", "l+q", "dpad"] {
            assert_eq!(normal(bad), None, "{bad:?}");
        }
    }

    #[test]
    fn a_name_is_the_controllers_own_button() {
        assert_eq!(parse("l+r", NINTENDO_FACES), all(1 << 9 | 1 << 10));
        assert_eq!(parse("ls+rs", NINTENDO_FACES), all(1 << 7 | 1 << 8));
        assert_eq!(parse("zl+zr", XBOX_FACES), all(1 << 15 | 1 << 16));
        assert_eq!(parse("home", NINTENDO_FACES), all(1 << 5));
        assert_eq!(parse("touchpad+gl", NINTENDO_FACES), all(1 << 31 | 1 << 18));
    }

    #[test]
    fn a_face_letter_is_where_the_games_face_is() {
        assert_eq!(parse("a", NINTENDO_FACES), all(1 << EAST));
        assert_eq!(parse("a", XBOX_FACES), all(1 << SOUTH));
        assert_eq!(parse("y+minus", XBOX_FACES), all(1 << NORTH | 1 << 4));
        assert_eq!(parse("a", [0, 1 << SOUTH, 1 << NORTH, 1 << WEST]), None, "A on no input: never held");
        assert_eq!(parse("south", XBOX_FACES), all(1 << SOUTH), "the position's own name");
        // (the same inputs, whatever the names: a clash)
        assert_eq!(parse("a+r", NINTENDO_FACES), parse("east+r", NINTENDO_FACES));
    }

    #[test]
    fn a_face_on_two_inputs_is_held_by_either_alone_or_in_a_chord() {
        // (the game's Y on the left face button and on a back paddle, its second slot)
        let faces = [1 << EAST, 1 << SOUTH, 1 << NORTH, 1 << WEST | 1 << 18];
        let y = parse("y", faces).unwrap();
        assert!(y.held(1 << WEST) && y.held(1 << 18), "{y:?}");
        assert!(!y.held(1 << SOUTH));
        let chord = parse("y+minus", faces).unwrap();
        assert!(chord.held(1 << 18 | 1 << 4) && chord.held(1 << WEST | 1 << 4));
        assert!(!chord.held(1 << 18), "minus too");
        assert_eq!(chord.pressing(1 << 18 | 1 << 4 | 1 << 9), 1 << 18 | 1 << 4, "what it holds, not L beside it");
        assert_eq!(chord.inputs(), 1 << WEST | 1 << 18 | 1 << 4);
        assert_eq!(parse("y+west", faces), all(1 << WEST), "a face held by the input named beside it");
        assert!(!Chord::default().held(u32::MAX), "none is never held");
    }

    #[test]
    fn a_reserved_input_leaves_a_face_its_others() {
        // (Y on the left face button and on GL, and GL the Insert menu's button: "y" is the left face button alone)
        let faces = [1 << EAST, 1 << SOUTH, 1 << NORTH, 1 << WEST | 1 << 18];
        let y = parse("y+minus", faces).unwrap();
        assert_eq!(y.without(1 << 18), all(1 << WEST | 1 << 4));
        assert_eq!(y.without(1 << 5), Some(y), "Home is none of it");
        assert_eq!(parse("y", [0, 0, 0, 1 << 18]).unwrap().without(1 << 18), None, "Y on GL alone: the menu's");
        assert_eq!(parse("home+l", faces).unwrap().without(1 << 5), None, "a chord holding it: the menu's");
    }

    #[test]
    fn a_chord_is_written_with_its_faces_letters_and_read_back() {
        assert_eq!(name(1 << 9 | 1 << 10, NINTENDO_FACES), "l+r");
        assert_eq!(name(1 << EAST | 1 << 6, NINTENDO_FACES), "a+plus");
        assert_eq!(name(1 << EAST | 1 << 6, XBOX_FACES), "b+plus");
        assert_eq!(name(1 << SOUTH, NONE), "south", "a face no control is on");
        assert_eq!(name(1 << 22 | 1 << 26, NINTENDO_FACES), "", "the sticks' ways are no inputs");
        for faces in [NINTENDO_FACES, XBOX_FACES, [0, 1 << EAST, 0, 1 << NORTH]] {
            for at in (0..32).filter(|a| INPUTS >> a & 1 != 0) {
                let mask = 1u32 << at | 1 << 9;
                let text = name(mask, faces);
                assert!(valid(&text), "{text}");
                assert_eq!(parse(&text, faces).map(|c| c.inputs()), Some(mask), "{text} under {faces:?}");
            }
        }
    }

    #[test]
    fn the_right_sticks_ways_are_a_notes_inputs_only() {
        let ways = [1u32 << 26, 1 << 27, 1 << 28, 1 << 29];
        for (way, text) in ways.into_iter().zip(["rsUp", "rsDown", "rsLeft", "rsRight"]) {
            assert_eq!(name_of(way, NINTENDO_FACES, NOTE_INPUTS), text);
            assert_eq!(parse_of(text, NINTENDO_FACES, NOTE_INPUTS).map(|c| c.inputs()), Some(way));
            assert_eq!(parse_of(&text.to_uppercase(), NONE, NOTE_INPUTS).map(|c| c.inputs()), Some(way));
            assert_eq!(name(way, NINTENDO_FACES), "", "no chord holds a way");
            assert_eq!(parse(text, NINTENDO_FACES), None);
            assert!(!valid(text));
        }
        assert_eq!(name_of(1 << 9, NINTENDO_FACES, NOTE_INPUTS), "l", "a note's buttons as anyone's");
    }

    #[test]
    fn a_shoulder_or_paddle_is_its_own_name_with_a_face_moved_onto_it() {
        // (the game's A moved onto L, and its Y onto a paddle beside the left face button)
        let faces = [1 << 9, 1 << SOUTH, 1 << NORTH, 1 << WEST | 1 << 18];
        assert_eq!(name(1 << 9, faces), "l", "the shoulder, which A moving again leaves where it is");
        assert_eq!(name(1 << 18, faces), "gl");
        assert_eq!(name(1 << WEST | 1 << 9, faces), "y+l", "a face position by its letter");
    }

    #[test]
    fn a_face_on_two_face_buttons_is_written_by_the_buttons_position() {
        // (the game's A on the right face button and, its second slot, the bottom one)
        let faces = [1 << EAST | 1 << SOUTH, 1 << SOUTH, 1 << NORTH, 1 << WEST];
        assert_eq!(name(1 << EAST, faces), "east", "which of A's two buttons it was");
        assert_eq!(name(1 << SOUTH | 1 << 9, faces), "b+l", "B is on the bottom one alone");
        assert_eq!(parse(&name(1 << EAST, faces), faces), all(1 << EAST));
    }
}
