//! The places in the game's layouts (`UI/Layout2Archive/Common.*.blarc`, BFFH layouts) that follow the controls: the
//! Talk ring's buttons (`ring.bin`, with the staff's notes' parts) and the ocarina hint's icons (`<face>/hint.bin`).
//! `host/prompts.c` writes what they say over the unpacked archive (`prompts/Common.blarc`) for the controls in use.
//!
//! ```text
//! ring.bin: "HPRG", u32 count, then each: u8 group (HOS_SW_A..Y), u8 the Switch button placed, u8 place (east south
//!           north west), u8 0, u32 runs, the runs (u32 offset, u32 length, the bytes); placed 0xff: written whatever
//!           the controls, 0xfe: while the group's ocarina note is on an input of another shape ([`note_entries`])
//! hint.bin: "HPHN", u32 count of pad inputs, each one's icon's extra width (f32, layout units), u32 panes, then each:
//!           u32 offset (of its x in Common.blarc), u8 slot (0-4 the notes' icons in the hint's order, 5 the text),
//!           u8 0 x3, f32 its x
//! ```

use super::faces::sw;

/// The layout archive, under the romfs.
pub const LAYOUTS: &str = "UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.blarc.zs";

pub(super) fn f32_at(d: &[u8], at: usize) -> Option<f32> {
    Some(f32::from_le_bytes(d.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

pub(super) fn u32_at(d: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_le_bytes(d.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

pub(super) fn u64_at(d: &[u8], at: usize) -> Option<usize> {
    Some(u64::from_le_bytes(d.get(at..at.checked_add(8)?)?.try_into().ok()?) as usize)
}

fn find(hay: &[u8], needle: &[u8], from: usize, to: usize) -> Option<usize> {
    hay.get(from..to)?.windows(needle.len()).position(|w| w == needle).map(|i| from + i)
}

/// The (start, end) of each BFFH layout in the archive that is the layout `name`.
pub fn layout_copies(blarc: &[u8], name: &str) -> Vec<(usize, usize)> {
    let mut starts = Vec::new();
    let mut at = 0;
    while let Some(i) = find(blarc, b"BFFH", at, blarc.len()) {
        starts.push(i);
        at = i + 4;
    }
    let mut mark = vec![0];
    mark.extend_from_slice(name.as_bytes());
    mark.extend_from_slice(b"\0RootPane\0");
    let ends: Vec<usize> = starts.iter().skip(1).copied().chain(std::iter::once(blarc.len())).collect();
    starts.into_iter().zip(ends).filter(|&(a, z)| find(blarc, &mark, a, z).is_some_and(|i| i > 0)).collect()
}

/// A run of bytes to write over the archive.
pub type Run = (usize, Vec<u8>);

/// `runs` without those that reach past a file of `len` bytes (the host writes a run where the game's file is).
pub fn keep_within(runs: &mut Vec<Run>, len: usize) {
    runs.retain(|(o, v)| o.checked_add(v.len()).is_some_and(|end| end <= len));
}

/// One of `ring.bin`'s entries.
pub struct RingEntry {
    /// The group (`HOS_SW_A..Y`).
    pub group: u8,
    /// The Switch button placed.
    pub placed: u8,
    /// The place (east, south, north, west).
    pub place: u8,
    /// What to write.
    pub runs: Vec<Run>,
}

/// The Talk ring's places (layout units from its centre): east, south, north, west.
const RING_PLACES: [(f32, f32); 4] = [(80.0, 0.0), (0.0, -80.0), (0.0, 80.0), (-80.0, 0.0)];
/// A ring group: its Switch button, its base's pane, the others' letters' panes, its big button's pane.
type RingGroup = (&'static str, usize, [(&'static str, usize); 3], usize);

/// Each group's panes (in the layout's order): its base, the others' letters, its big button (then its five children).
const RING_GROUPS: [RingGroup; 4] = [
    ("a", 5, [("b", 6), ("x", 7), ("y", 8)], 9),
    ("b", 16, [("a", 17), ("x", 18), ("y", 19)], 20),
    ("x", 27, [("a", 28), ("b", 29), ("y", 30)], 31),
    ("y", 38, [("a", 39), ("b", 40), ("x", 41)], 42),
];
/// The group whose big button is at each place gives the base's look and the button's banner.
const RING_AT: [&str; 4] = ["a", "b", "x", "y"];
/// The label among a big button's five children (`T_Guide?_00`, the fourth).
const LABEL: usize = 4;
/// In a pane's record: the byte of its anchor (where it hangs from its parent, and its own origin).
const ANCHOR: usize = 0x39;
/// In a pane's record: its index in its kind's table (u16).
const KIND_INDEX: usize = 0x42;
/// In the layout's header: its text panes' entries (a table of their offsets).
const TEXTS: usize = 0x180;
/// In a text pane's entry: its text's alignment (the horizontal first: 0 left, 2 right) and two more words.
const TEXT_ALIGN: usize = 0x70;
const TEXT_ALIGN_LEN: usize = 12;

/// `ring.bin`'s entries (`DoCommand_00`, four copies): one group per Switch button an action can be on, each its base,
/// its big button and the three others' letters, put where each pad input is. `None` when the layout is not the one
/// known.
pub fn ring_entries(blarc: &[u8]) -> Option<Vec<RingEntry>> {
    // (a pane's record: its transform (rotation, scale, translation) first, then parent, size, material)
    let pane = |k: usize| 0x968 + k * 0x44 - 0x28;
    let found = layout_copies(blarc, "DoCommand_00");
    let &(first, end) = found.first()?;
    let copies: Vec<usize> = found.iter().map(|c| c.0).collect();
    let lay = blarc.get(first..end)?;
    // (`len` bytes of the layout from `at`: `None` for a range past its end, so a short or damaged copy is no layout
    // known rather than a panic)
    let bytes = |at: usize, len: usize| lay.get(at..at.checked_add(len)?);
    // (a text pane's entry in the layout's table of its text panes: the pane's index in it is its record's +0x42)
    let text_entry = |k: usize| -> Option<usize> {
        let i = usize::from(u16::from_le_bytes(bytes(pane(k) + KIND_INDEX, 2)?.try_into().ok()?));
        u64_at(lay, u64_at(lay, TEXTS)?.checked_add(8 * i)?)
    };
    for (_, base, _, _) in RING_GROUPS {
        if (f32_at(lay, pane(base) + 0x2c)?, f32_at(lay, pane(base) + 0x30)?) != (320.0, 320.0) {
            return None;
        }
    }
    let group_of = |name: &str| RING_GROUPS.iter().find(|g| g.0 == name).expect("a group");
    let mut out = Vec::new();
    for &(group, base, small, btn) in &RING_GROUPS {
        for (place, xy) in RING_PLACES.iter().enumerate() {
            let &(_, tb, _, tbtn) = group_of(RING_AT[place]);
            let mut parts: Vec<(usize, &[u8])> = vec![
                (pane(base) + 0x10, bytes(pane(tb) + 0x10, 8)?), // (the base's scale, its material)
                (pane(base) + 0x3c, bytes(pane(tb) + 0x3c, 4)?),
                (pane(btn) + 0x1c, bytes(pane(tbtn) + 0x1c, 8)?), // (the button, its banner and text)
            ];
            for c in 1..6 {
                parts.push((pane(btn + c), bytes(pane(tbtn + c), 0x24)?));
                // (and how it hangs, as the place's own: the Switch's west button hangs its label to the left of the
                // button, its text right-aligned to end beside it; the others to the right, left-aligned. A label
                // moved from or to the west keeping its own lands on the button's icon (Ganon's "Finish" on Y at
                // the top), or away from its bar)
                parts.push((pane(btn + c) + ANCHOR, bytes(pane(tbtn + c) + ANCHOR, 1)?));
            }
            let (label, its) = (text_entry(btn + LABEL)?, text_entry(tbtn + LABEL)?);
            let label_align = label.checked_add(TEXT_ALIGN)?;
            bytes(label_align, TEXT_ALIGN_LEN)?; // (the label's own entry within the layout too)
            parts.push((label_align, bytes(its.checked_add(TEXT_ALIGN)?, TEXT_ALIGN_LEN)?));
            let runs = copies.iter().flat_map(|&c| parts.iter().map(move |(o, v)| (c + o, v.to_vec()))).collect();
            out.push(RingEntry { group: sw(group) as u8, placed: sw(group) as u8, place: place as u8, runs });
            for &(other, k) in &small {
                let mut xyb = xy.0.to_le_bytes().to_vec();
                xyb.extend_from_slice(&xy.1.to_le_bytes());
                let runs = copies.iter().map(|&c| (c + pane(k) + 0x1c, xyb.clone())).collect();
                out.push(RingEntry { group: sw(group) as u8, placed: sw(other) as u8, place: place as u8, runs });
            }
        }
    }
    // (a copy too near the archive's end to hold its panes: its runs would write past the file, so they are left out)
    for e in &mut out {
        keep_within(&mut e.runs, blarc.len());
    }
    Some(out)
}

/// The staff's note, one layout with every note in it.
const NOTE: &str = "PaOcarinaSingleNote_00";
/// Its blank notes (the note to play, in one colour) that the game draws from another note's picture, the same shape on
/// the Switch: A's and Y's from X's, L's from R's mirrored. Each with its own note's pane.
const BLANKS: [(&str, &str); 3] = [("P_Blank_01", "P_Y_00"), ("P_Blank_02", "P_A_00"), ("P_Blank_03", "P_L_00")];
/// Each note's Switch button, its pane, and the panes round it that the game draws in its Switch button's shape: the
/// shadows under the blank note and the played one, the melody's flash and the played note's ripple (`P_Sh_0n`,
/// `P_Flash_0n`, `P_Flash_01_0n`, n the note's number here). One picture for L's and R's, one for the others'.
const NOTE_SHAPES: [(&str, &str, &str); 7] = [
    ("x", "P_X_00", "P_X_Sh_00"),
    ("y", "P_Y_00", "P_Y_Sh_00"),
    ("a", "P_A_00", "P_A_Sh_00"),
    ("l", "P_L_00", "P_L_Sh_00"),
    ("r", "P_R_00", "P_R_Sh_00"),
    ("r", "P_R_02", "P_R_Sh_01"),
    ("b", "P_B_00", "P_B_Sh_02"),
];
/// In a material's record: the index of its texture (u32).
const TEXTURE_INDEX: usize = 0x14;
/// `placed` of an entry written whatever the controls.
const ALWAYS: u8 = 0xff;
/// `placed` of an entry written while its group's ocarina note is on an input of another shape than its Switch button's
/// (`host/prompts.c` `note_shape_kept`).
const OTHER_SHAPE: u8 = 0xfe;

/// Where a material's texture's scale is (f32 x, y): past a word, its translation and its rotation, where its record's
/// first pointer leads. `None` when what is there is no scale of the game's notes (1, or -1 mirrored).
fn texture_scale(lay: &[u8], material: usize) -> Option<usize> {
    let at = u64_at(lay, u64_at(lay, material)?)?.checked_add(16)?;
    let one = |at: usize| f32_at(lay, at).is_some_and(|v| v.abs() == 1.0);
    (one(at) && one(at.checked_add(4)?)).then_some(at)
}

/// The staff's notes' parts drawn from their own note's picture, the way round that one is: the blank notes always, and
/// each note's shadows, flash and ripple while it is on an input of another shape than its Switch button's. The game's
/// would show round the note's icon as a second shape (L on the right stick over a shoulder button's). `None` when the
/// layout is not the one known.
pub fn note_entries(blarc: &[u8]) -> Option<Vec<RingEntry>> {
    let mut blanks = Vec::new();
    let mut shapes = vec![Vec::new(); NOTE_SHAPES.len()];
    for (a, z) in layout_copies(blarc, NOTE) {
        let lay = blarc.get(a..z)?;
        // (the materials' names, their records and their count)
        let materials = layout_table(lay, 0x138, 0x140, 0x150)?;
        let of = |name: &str| materials.iter().find(|(n, _)| n == name).map(|m| m.1);
        let as_note = |pane: &str, note: &str, runs: &mut Vec<Run>| {
            let (to, from) = (of(pane)?, of(note)?);
            let index = (to.checked_add(TEXTURE_INDEX)?, from.checked_add(TEXTURE_INDEX)?, 4);
            for (to, from, len) in [index, (texture_scale(lay, to)?, texture_scale(lay, from)?, 8)] {
                lay.get(to..to.checked_add(len)?)?;
                runs.push((a + to, lay.get(from..from.checked_add(len)?)?.to_vec()));
            }
            Some(())
        };
        for (blank, note) in BLANKS {
            as_note(blank, note, &mut blanks)?;
        }
        for (n, ((_, note, shadow), runs)) in NOTE_SHAPES.iter().zip(&mut shapes).enumerate() {
            for pane in [format!("P_Sh_0{n}"), shadow.to_string(), format!("P_Flash_0{n}"), format!("P_Flash_01_0{n}")]
            {
                as_note(&pane, note, runs)?;
            }
        }
    }
    if blanks.is_empty() {
        return None;
    }
    let mut out = vec![RingEntry { group: ALWAYS, placed: ALWAYS, place: 0, runs: blanks }];
    out.extend(NOTE_SHAPES.iter().zip(shapes).map(|((s, _, _), runs)| RingEntry {
        group: sw(s) as u8,
        placed: OTHER_SHAPE,
        place: 0,
        runs,
    }));
    Some(out)
}

/// `ring.bin`'s bytes.
pub fn ring_bin(entries: &[RingEntry]) -> Vec<u8> {
    let mut out = b"HPRG".to_vec();
    out.extend_from_slice(&(entries.len() as u32).to_le_bytes());
    for e in entries {
        out.extend_from_slice(&[e.group, e.placed, e.place, 0]);
        put_runs(&mut out, &e.runs);
    }
    out
}

/// Runs as `u32 count`, then each `u32 offset, u32 length, the bytes`.
pub fn put_runs(out: &mut Vec<u8>, runs: &[Run]) {
    out.extend_from_slice(&(runs.len() as u32).to_le_bytes());
    for (off, data) in runs {
        out.extend_from_slice(&(*off as u32).to_le_bytes());
        out.extend_from_slice(&(data.len() as u32).to_le_bytes());
        out.extend_from_slice(data);
    }
}

/// The ocarina's hints ("Play a note" and the notes' icons, and while a song is taught to the scarecrow): each icon a
/// text pane of its own, drawn from its left, 90 apart, room for the game's icons.
const HINTS: [&str; 3] = ["PaGuideKeyOcarinaInput_00", "PaGuideKeyOcarinaInput_01", "PaGuideKeyCapture_00"];
const HINT_PANES: [&str; 6] = ["T_Icon_00", "T_Icon_01", "T_Icon_02", "T_Icon_03", "T_Icon_04", "T_Guide_00"];
/// The widest advance the game's spacing holds (its own shoulder icons; font units).
const HINT_FITS: f64 = 720.0;
/// Layout units per font unit (the icons' panes draw the font at 100 per 1000 em).
const HINT_SCALE: f64 = 0.1;

/// A BFFH layout's panes: (name, its record's offset); the header gives the names' table (+0x118), the records' table
/// (+0x120) and the count (+0x130).
pub(super) fn layout_panes(lay: &[u8]) -> Option<Vec<(String, usize)>> {
    layout_table(lay, 0x118, 0x120, 0x130)
}

/// One of a BFFH layout's tables of named records: (name, its record's offset), from where the header has the names'
/// table, the records' and their count.
fn layout_table(lay: &[u8], names: usize, recs: usize, count: usize) -> Option<Vec<(String, usize)>> {
    let (names, recs, n) = (u64_at(lay, names)?, u64_at(lay, recs)?, u32_at(lay, count)? as usize);
    // (each record is 8 bytes of each table: no more of them than the layout holds)
    let n = n.min(lay.len() / 8);
    let mut out = Vec::with_capacity(n);
    for k in 0..n {
        let name = u64_at(lay, names.checked_add(8 * k)?)?;
        let end = lay.get(name..)?.iter().position(|&b| b == 0)? + name;
        out.push((String::from_utf8_lossy(&lay[name..end]).into_owned(), u64_at(lay, recs.checked_add(8 * k)?)?));
    }
    Some(out)
}

/// The hint's panes in every copy: (offset of an x, slot, x); `None` when the layouts are not the ones known. Each
/// pane's x, and the keys of its x in the layout's animation (a curve's values are an array (u64 offset of the floats,
/// u32 count, u32 4, the floats) of (value, slope) pairs, taken when every value is a pane's x and every slope 0).
pub fn hint_panes(blarc: &[u8]) -> Option<Vec<(usize, u8, f32)>> {
    let mut out = Vec::new();
    for name in HINTS {
        for (a, z) in layout_copies(blarc, name) {
            let lay = &blarc[a..z];
            let panes = layout_panes(lay)?;
            let mut xs: Vec<(f32, u8)> = Vec::new();
            for (slot, p) in HINT_PANES.iter().enumerate() {
                let rec = panes.iter().find(|(n, _)| n == p)?.1.checked_add(0x1c)? - 0x1c;
                let x = f32_at(lay, rec + 0x1c)?;
                if !xs.iter().any(|e| e.0 == x) {
                    xs.push((x, slot as u8));
                }
                out.push((a + rec + 0x1c, slot as u8, x));
            }
            let mut o = 0;
            while o + 16 < lay.len() {
                let (at, n, size) = (u64_at(lay, o)?, u32_at(lay, o + 8)? as usize, u32_at(lay, o + 12)?);
                if at == o + 16 && size == 4 && (2..=64).contains(&n) && n % 2 == 0 && o + 16 + 4 * n <= lay.len() {
                    let v: Vec<f32> = (0..n).map(|k| f32_at(lay, at + 4 * k).unwrap_or(0.0)).collect();
                    if let Some(&(_, slot)) = xs.iter().find(|e| e.0 == v[0])
                        && v.iter().step_by(2).all(|&k| k == v[0])
                        && v.iter().skip(1).step_by(2).all(|&s| s == 0.0)
                    {
                        out.extend((0..n / 2).map(|k| (a + at + 8 * k, slot, v[0])));
                    }
                }
                o += 8;
            }
        }
    }
    (!out.is_empty()).then_some(out)
}

/// `hint.bin`'s bytes, of a face's icons' advances (per pad input; the keyboard's per key code).
pub fn hint_bin(widths: &[u16], panes: &[(usize, u8, f32)]) -> Vec<u8> {
    let mut out = b"HPHN".to_vec();
    out.extend_from_slice(&(widths.len() as u32).to_le_bytes());
    for &w in widths {
        let extra = ((f64::from(w) - HINT_FITS).max(0.0) * HINT_SCALE).round_ties_even();
        out.extend_from_slice(&(extra as f32).to_le_bytes());
    }
    out.extend_from_slice(&(panes.len() as u32).to_le_bytes());
    for &(at, slot, x) in panes {
        out.extend_from_slice(&(at as u32).to_le_bytes());
        out.extend_from_slice(&[slot, 0, 0, 0]);
        out.extend_from_slice(&x.to_le_bytes());
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn runs_past_the_file_are_left_out() {
        let mut runs: Vec<Run> = vec![(0, vec![1; 4]), (96, vec![2; 4]), (98, vec![3; 4]), (usize::MAX, vec![4])];
        keep_within(&mut runs, 100);
        assert_eq!(runs, [(0, vec![1; 4]), (96, vec![2; 4])]);
    }

    #[test]
    fn a_hint_s_widths_past_what_fits() {
        let b = hint_bin(&[700, 900], &[(16, 2, 45.0)]);
        assert_eq!(&b[..8], b"HPHN\x02\0\0\0");
        assert_eq!(f32::from_le_bytes(b[8..12].try_into().unwrap()), 0.0);
        assert_eq!(f32::from_le_bytes(b[12..16].try_into().unwrap()), 18.0);
        assert_eq!(b.len(), 16 + 4 + 12);
    }

    /// How a label hangs in the made-up layout: (its anchor byte, its text's alignment words), as the game's: the
    /// Switch's west button (Y) hangs its label to the left, right-aligned; the others to the right, left-aligned.
    fn hangs(group: &str) -> (u8, [u32; 3]) {
        if group == "y" { (0x59, [2, 1, 2]) } else { (0x49, [0, 1, 0]) }
    }

    /// The made-up layout's text panes' table, and each label's entry (its index in that table at its record's +0x42).
    const TEXT_TABLE: usize = 0x2800;
    const TEXT_ENTRIES: usize = 0x2900;
    const TEXT_ENTRY: usize = 0x100;

    /// A made-up `DoCommand_00` as `ring_entries` reads it: the four groups' bases 320 by 320, and each big button's
    /// label (`T_Guide?_00`, its fourth child) hanging as the game's ([`hangs`]): its anchor byte in its record and its
    /// alignment in its text entry.
    fn do_command() -> Vec<u8> {
        let pane = |k: usize| 0x968 + k * 0x44 - 0x28;
        let mut b = b"BFFH\0DoCommand_00\0RootPane\0".to_vec();
        b.resize(0x3000, 0);
        b[TEXTS..TEXTS + 8].copy_from_slice(&(TEXT_TABLE as u64).to_le_bytes());
        for (i, &(group, base, _, btn)) in RING_GROUPS.iter().enumerate() {
            for at in [pane(base) + 0x2c, pane(base) + 0x30] {
                b[at..at + 4].copy_from_slice(&320.0f32.to_le_bytes());
            }
            let (anchor, align) = hangs(group);
            let label = pane(btn + LABEL);
            b[label + ANCHOR] = anchor;
            b[label + KIND_INDEX..label + KIND_INDEX + 2].copy_from_slice(&(i as u16).to_le_bytes());
            let entry = TEXT_ENTRIES + i * TEXT_ENTRY;
            b[TEXT_TABLE + 8 * i..TEXT_TABLE + 8 * i + 8].copy_from_slice(&(entry as u64).to_le_bytes());
            for (w, v) in align.iter().enumerate() {
                b[entry + TEXT_ALIGN + 4 * w..entry + TEXT_ALIGN + 4 * w + 4].copy_from_slice(&v.to_le_bytes());
            }
        }
        b
    }

    /// Every Switch button's label at every place on the ring (every Layout preset's, and any controls of a player's
    /// own) hangs as that place's own label does: the side and the alignment the game draws there.
    #[test]
    fn a_label_moved_to_any_place_hangs_as_that_place_s() {
        let pane = |k: usize| 0x968 + k * 0x44 - 0x28;
        let base = do_command();
        let entries = ring_entries(&base).expect("the layout known");
        for (gi, &(group, _, _, btn)) in RING_GROUPS.iter().enumerate() {
            for place in 0..4u8 {
                let mut lay = base.clone();
                for e in
                    entries.iter().filter(|e| e.group == sw(group) as u8 && e.placed == e.group && e.place == place)
                {
                    for (o, v) in &e.runs {
                        lay[*o..*o + v.len()].copy_from_slice(v);
                    }
                }
                let entry = TEXT_ENTRIES + gi * TEXT_ENTRY;
                let align: Vec<u32> = (0..3)
                    .map(|w| u32::from_le_bytes(lay[entry + TEXT_ALIGN + 4 * w..][..4].try_into().unwrap()))
                    .collect();
                let (anchor, want) = hangs(RING_AT[place as usize]);
                assert_eq!(
                    (lay[pane(btn + LABEL) + ANCHOR], align.as_slice()),
                    (anchor, want.as_slice()),
                    "Switch {group}'s label at place {place} hangs as that place's (Ganon's \"Finish\" on Y at the top: \
                     not over the icon, not away from its bar)"
                );
            }
        }
    }

    #[test]
    fn a_short_or_damaged_layout_is_no_layout_known() {
        let pane = |k: usize| 0x968 + k * 0x44 - 0x28;
        // (cut after the bases, before the last button's children: the bases' sizes read as the game's)
        let mut short = do_command();
        short.truncate(pane(42 + LABEL));
        assert!(ring_entries(&short).is_none(), "a copy that ends inside the panes");
        // (a label's text entry far past the layout, near the end of the address space)
        let mut far = do_command();
        far[TEXT_TABLE..TEXT_TABLE + 8].copy_from_slice(&(usize::MAX as u64 - 4).to_le_bytes());
        assert!(ring_entries(&far).is_none(), "a text entry past the layout");
    }

    /// Every material [`note_entries`] reads.
    fn note_materials() -> Vec<String> {
        let mut all: Vec<String> = BLANKS.iter().map(|b| b.0.to_string()).collect();
        for (n, (_, note, shadow)) in NOTE_SHAPES.iter().enumerate() {
            all.extend([note.to_string(), shadow.to_string()]);
            all.extend([format!("P_Sh_0{n}"), format!("P_Flash_0{n}"), format!("P_Flash_01_0{n}")]);
        }
        all
    }

    const NOTE_RECORDS: usize = 0x1000;

    /// A made-up staff's note: each material its own texture's index, L's parts mirrored as the game has them.
    fn single_note() -> Vec<u8> {
        let mut b = b"BFFH\0PaOcarinaSingleNote_00\0RootPane\0".to_vec();
        b.resize(0x3000, 0);
        let put = |b: &mut Vec<u8>, at: usize, v: &[u8]| b[at..at + v.len()].copy_from_slice(v);
        let all = note_materials();
        for (at, v) in [(0x138, 0x200u64), (0x140, 0x400), (0x150, all.len() as u64)] {
            put(&mut b, at, &v.to_le_bytes());
        }
        for (i, name) in all.iter().enumerate() {
            let (text, rec) = (0x600 + 0x20 * i, NOTE_RECORDS + 0x80 * i);
            put(&mut b, text, name.as_bytes());
            put(&mut b, 0x200 + 8 * i, &(text as u64).to_le_bytes());
            put(&mut b, 0x400 + 8 * i, &(rec as u64).to_le_bytes());
            put(&mut b, rec, &(rec as u64 + 0x40).to_le_bytes());
            put(&mut b, rec + 0x40, &(rec as u64 + 0x48).to_le_bytes());
            put(&mut b, rec + TEXTURE_INDEX, &(i as u32).to_le_bytes());
            let mirrored = ["P_Blank_03", "P_L_Sh_00", "P_Flash_03", "P_Flash_01_03"].contains(&name.as_str());
            put(&mut b, rec + 0x58, &(if mirrored { -1.0f32 } else { 1.0 }).to_le_bytes());
            put(&mut b, rec + 0x5c, &1.0f32.to_le_bytes());
        }
        b
    }

    /// Every blank note of every copy draws its own note's picture, the way round that one is, whatever the controls;
    /// each note's shadows, flash and ripple do with that note's own entry alone.
    #[test]
    fn a_note_s_parts_draw_its_own_picture() {
        let all = note_materials();
        let rec = |name: &str| NOTE_RECORDS + 0x80 * all.iter().position(|n| n == name).unwrap();
        let one = single_note();
        let mut two = one.clone();
        two.extend_from_slice(&one);
        let entries = note_entries(&two).expect("the layout known");
        let want = |e: &RingEntry| -> Vec<(String, &str)> {
            match e.placed {
                ALWAYS => BLANKS.iter().map(|b| (b.0.to_string(), b.1)).collect(),
                _ => NOTE_SHAPES
                    .iter()
                    .enumerate()
                    .filter(|(_, n)| u32_at(&e.runs[0].1, 0) == u32_at(&one, rec(n.1) + TEXTURE_INDEX))
                    .flat_map(|(n, &(s, note, shadow))| {
                        assert_eq!((e.placed, e.group), (OTHER_SHAPE, sw(s) as u8));
                        [format!("P_Sh_0{n}"), shadow.into(), format!("P_Flash_0{n}"), format!("P_Flash_01_0{n}")]
                            .map(|p| (p, note))
                    })
                    .collect(),
            }
        };
        assert_eq!(entries.len(), 1 + NOTE_SHAPES.len());
        for e in &entries {
            let (mut got, mut expected) = (two.clone(), two.clone());
            for (o, v) in &e.runs {
                got[*o..*o + v.len()].copy_from_slice(v);
            }
            let parts = want(e);
            assert!(!parts.is_empty());
            for copy in [0, one.len()] {
                for (pane, note) in &parts {
                    for (at, len) in [(TEXTURE_INDEX, 4), (0x58, 8)] {
                        let (to, from) = (copy + rec(pane) + at, copy + rec(note) + at);
                        expected.copy_within(from..from + len, to);
                    }
                }
            }
            assert!(got == expected, "entry {} {:#x}", e.group, e.placed);
        }
        assert!(note_entries(&one[..NOTE_RECORDS + 0x100]).is_none(), "a copy cut short");
        let mut other = one.clone();
        other[NOTE_RECORDS + 0x58..NOTE_RECORDS + 0x5c].fill(0);
        assert!(note_entries(&other).is_none(), "no scale where one should be");
        assert!(note_entries(b"BFFH\0Other\0RootPane\0").is_none());
    }

    #[test]
    fn copies_by_name() {
        let mut a = b"BFFH....\0One\0RootPane\0".to_vec();
        a.extend_from_slice(b"BFFH\0Two\0RootPane\0");
        assert_eq!(layout_copies(&a, "Two"), [(22, a.len())]);
        assert!(ring_entries(&a).is_none());
        assert!(hint_panes(&a).is_none());
    }
}
