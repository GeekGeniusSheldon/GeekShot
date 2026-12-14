//! Two more button panes in the pause menu's System page layout (`PaSystemMenu_00`), added to the copy of the layout
//! the game is about to read. The page draws the panes its layout has, so a button needs one. The edit is made in
//! memory, to whatever layout the game loaded (the game's own or a mod's): no game file is written.
//!
//! The layout (BFFH) holds offsets from its start in its file; the game has turned them into addresses by the time it
//! reads one, so the edit takes the address the bytes' pointers are from (`base`; 0 as in the file), and [`rebase`]
//! turns them to where the copy goes. Nothing in it moves: what grows (the panes' and the parts' tables,
//! the new records and strings) is written after its end, the tables' pointers turned there and the file's size
//! raised. What is used of it:
//! - `0x118 + 32 * k`: dictionary `k`: u64 names table, u64 items table, u64 hashes table, u32 count. 0 holds the
//!   panes, 5 the parts.
//! - a pane's record, 0x44 bytes: `+0x1c` x, `+0x20` y (f32), `+0x34` the index after its subtree, `+0x38` its flags
//!   (bit 0 visible), `+0x40`'s high half its part's index.
//! - a part's record: `+0x40` its pane's index; offsets into itself, and a string with its pane's index.
//!
//! First worked out by prob in #290 (`nx2/pause_layout.py`).

/// How many buttons the page has room for below its own five.
pub const SLOTS: usize = 2;

/// The layout's panes as the game has them: any other list is a layout this does not know, left as it is.
const PANES: [&str; 13] = [
    "RootPane",
    "N_All_00",
    "N_InOut_00",
    "Pa_SystemController_00",
    "N_Element_00",
    "P_DecoLine_01",
    "P_DecoMark_00",
    "P_DecoLine_02",
    "Pa_Button_00",
    "Pa_Button_01",
    "Pa_Button_02",
    "Pa_Button_03",
    "Pa_Button_04",
];
/// The pane index of the first added slot.
pub const FIRST_PANE: usize = PANES.len();
/// The added panes' (and their parts') names, a slot each.
pub const NAMES: [&str; SLOTS] = ["Pa_Button_05", "Pa_Button_06"];

/// One native transform and fade for all the caption templates recycled by the tab viewport.
pub(crate) const TAB_ROW: &str = "N_ModTabs_00";
/// This covers the 48:9 canvas at minimum tab width.
pub(crate) static TAB_NAMES: std::sync::LazyLock<[String; 64]> =
    std::sync::LazyLock::new(|| std::array::from_fn(|i| format!("Pa_ModTab_{i:02}")));

const PANE_SIZE: usize = 0x44;
const PANE_PARENT: usize = 0x28;
const PANE_Y: usize = 0x20;
const PANE_END: usize = 0x34;
const PANE_FLAGS: usize = 0x38;
const PANE_PART: usize = 0x40;
const PART_PANE: usize = 0x40;
const DICTS: usize = 0x118;
const PANE_DICT: usize = 0;
const PART_DICT: usize = 5;
const FILE_SIZE: usize = 8;

fn u32_at(b: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_le_bytes(b.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

fn f32_at(b: &[u8], at: usize) -> Option<f32> {
    u32_at(b, at).map(f32::from_bits)
}

fn put_u32(b: &mut [u8], at: usize, v: u32) -> Option<()> {
    b.get_mut(at..at.checked_add(4)?)?.copy_from_slice(&v.to_le_bytes());
    Some(())
}

fn str_at(b: &[u8], at: usize) -> Option<&[u8]> {
    let rest = b.get(at..)?;
    rest.get(..rest.iter().position(|&c| c == 0)?)
}

/// The layout's size as its header says.
#[must_use]
pub fn size_of(head: &[u8]) -> Option<usize> {
    (head.get(..4)? == b"BFFH").then_some(())?;
    u32_at(head, FILE_SIZE).map(|n| n as usize)
}

/// A pointer at `at`, as an offset into the layout whose pointers are from `base`.
fn ptr_at(b: &[u8], at: usize, base: u64) -> Option<usize> {
    let v = u64::from_le_bytes(b.get(at..at.checked_add(8)?)?.try_into().ok()?);
    usize::try_from(v.checked_sub(base)?).ok()
}

fn put_ptr(b: &mut [u8], at: usize, offset: usize, base: u64) -> Option<()> {
    b.get_mut(at..at.checked_add(8)?)?.copy_from_slice(&(base + offset as u64).to_le_bytes());
    Some(())
}

/// Every pointer into the layout, which are from `from`, turned to be from `to`.
pub fn rebase(layout: &mut [u8], from: u64, to: u64) {
    let end = from + layout.len() as u64;
    for word in layout.as_chunks_mut::<8>().0 {
        let v = u64::from_le_bytes(*word);
        if (from..end).contains(&v) {
            *word = (v - from + to).to_le_bytes();
        }
    }
}

/// A dictionary: its header's offset, its three tables' and its count.
struct Dict {
    at: usize,
    base: u64,
    tables: [usize; 3],
    n: usize,
}

fn dict(b: &[u8], k: usize, base: u64) -> Option<Dict> {
    let at = DICTS + 32 * k;
    let tables = [ptr_at(b, at, base)?, ptr_at(b, at + 8, base)?, ptr_at(b, at + 16, base)?];
    let n = u32_at(b, at + 24)? as usize;
    (n <= 64).then_some(Dict { at, base, tables, n })
}

impl Dict {
    fn item(&self, b: &[u8], i: usize) -> Option<usize> {
        ptr_at(b, self.tables[1] + 8 * i, self.base)
    }

    fn name<'a>(&self, b: &'a [u8], i: usize) -> Option<&'a [u8]> {
        str_at(b, ptr_at(b, self.tables[0] + 8 * i, self.base)?)
    }
}

/// Appends `data` at the next multiple of `align`: where it went.
fn append(out: &mut Vec<u8>, data: &[u8], align: usize) -> usize {
    out.resize(out.len().next_multiple_of(align), 0);
    let at = out.len();
    out.extend_from_slice(data);
    at
}

/// The layout with [`SLOTS`] more buttons below the last, hidden; `None` when it is not the layout known.
#[must_use]
pub fn add_slots(layout: &[u8], base: u64) -> Option<Vec<u8>> {
    if size_of(layout)? != layout.len() {
        return None;
    }
    let panes = dict(layout, PANE_DICT, base)?;
    if panes.n != PANES.len() || (0..panes.n).any(|i| panes.name(layout, i) != Some(PANES[i].as_bytes())) {
        return None;
    }
    let last_pane = PANES.len() - 1;
    let y4 = f32_at(layout, panes.item(layout, last_pane)? + PANE_Y)?;
    let step = y4 - f32_at(layout, panes.item(layout, last_pane - 1)? + PANE_Y)?;
    let mut ancestors = Vec::new();
    for i in 0..last_pane {
        if u32_at(layout, panes.item(layout, i)? + PANE_END)? as usize == panes.n {
            ancestors.push(i);
        }
    }
    add_parts(layout, base, last_pane, &NAMES, step, &ancestors, None)
}

/// Add reusable captions by cloning the stock System caption within the native header.
pub(crate) fn add_tabs(layout: &[u8], base: u64) -> Option<Vec<u8>> {
    if size_of(layout)? != layout.len() {
        return None;
    }
    let panes = dict(layout, PANE_DICT, base)?;
    let original = (0..panes.n).find(|&i| panes.name(layout, i) == Some(b"Pa_Category_03"))?;
    let row = u32_at(layout, panes.item(layout, original)? + PANE_PARENT)? as usize;
    if row >= original || !panes.name(layout, row)?.starts_with(b"N_") {
        return None;
    }
    let mut parent = row;
    let mut ancestors = Vec::new();
    while parent < original {
        let record = panes.item(layout, parent)?;
        if u32_at(layout, record + PANE_END)? as usize == panes.n {
            ancestors.push(parent);
        }
        let next = u32_at(layout, record + PANE_PARENT)? as usize;
        if next >= parent {
            break;
        }
        parent = next;
    }
    // Inserting children inside the native row would renumber unrelated panes. Append a copy
    // of its group instead, keeping the complete row contiguous in the layout's traversal order.
    add_parts(layout, base, original, &*TAB_NAMES, 0.0, &ancestors, Some((TAB_ROW, row)))
}

fn add_parts(
    layout: &[u8],
    base: u64,
    template: usize,
    names: &[impl AsRef<str>],
    step: f32,
    ancestors: &[usize],
    group: Option<(&str, usize)>,
) -> Option<Vec<u8>> {
    let panes = dict(layout, PANE_DICT, base)?;
    let parts = dict(layout, PART_DICT, base)?;
    let pane4 = panes.item(layout, template)?;
    let y4 = f32_at(layout, pane4 + PANE_Y)?;
    let part_index = (u32_at(layout, pane4 + PANE_PART)? >> 16) as usize;
    let part4 = parts.item(layout, part_index)?;
    let part_end = (0..parts.n)
        .filter_map(|i| parts.item(layout, i))
        .filter(|&v| v > part4)
        .min()
        .unwrap_or(part4 + 0xa0)
        .min(layout.len());
    if parts.name(layout, part_index)? != panes.name(layout, template)?
        || u32_at(layout, part4 + PART_PANE)? as usize != template
    {
        return None;
    }
    let record4 = layout.get(pane4..pane4 + PANE_SIZE)?;
    let part_record = layout.get(part4..part_end)?;

    let mut out = layout.to_vec();
    // (per table: names, items, hashes; the hashes' entries are 0, so the lookup compares names)
    let mut pane_adds: [Vec<usize>; 3] = Default::default();
    let mut part_adds: [Vec<usize>; 3] = Default::default();
    let first = panes.n + usize::from(group.is_some());
    let end = u32::try_from(first + names.len()).ok()?;
    if let Some((name, row)) = group {
        let at = panes.item(layout, row)?;
        let mut pane = layout.get(at..at + PANE_SIZE)?.to_vec();
        put_u32(&mut pane, PANE_PARENT, u32::try_from(*ancestors.iter().max()?).ok()?)?;
        put_u32(&mut pane, PANE_END, end)?;
        pane[PANE_FLAGS] &= !1;
        pane_adds[0].push(append(&mut out, &[name.as_bytes(), b"\0"].concat(), 1));
        pane_adds[1].push(append(&mut out, &pane, 4));
        pane_adds[2].push(0);
    }
    let old_index = format!("{template}\0");
    for (slot, name) in names.iter().enumerate() {
        let pane_index = first + slot;
        let part_index = parts.n + slot;
        let name_at = append(&mut out, &[name.as_ref().as_bytes(), b"\0"].concat(), 1);
        let index_at = append(&mut out, format!("{pane_index}\0").as_bytes(), 1);

        let mut pane = record4.to_vec();
        let y = y4 + step * (slot + 1) as f32;
        put_u32(&mut pane, PANE_Y, y.to_bits())?;
        // System replacements can place the last button outside N_InOut_00. Its copies
        // keep that parent. Only the tab copies move into a newly appended group.
        if group.is_some() {
            put_u32(&mut pane, PANE_PARENT, u32::try_from(panes.n).ok()?)?;
        }
        put_u32(&mut pane, PANE_END, u32::try_from(pane_index + 1).ok()?)?;
        pane[PANE_FLAGS] &= !1;
        put_u32(&mut pane, PANE_PART, (u32::try_from(part_index).ok()? << 16) | 0xffff)?;
        let pane_at = append(&mut out, &pane, 4);

        let mut part = part_record.to_vec();
        let part_at = append(&mut out, &[], 8);
        for o in (0..part.len().saturating_sub(7)).step_by(8) {
            let Some(v) = ptr_at(&part, o, base) else { continue };
            if (part4..part_end).contains(&v) {
                put_ptr(&mut part, o, v - part4 + part_at, base)?;
            } else if v != 0 && layout.get(v..).is_some_and(|rest| rest.starts_with(old_index.as_bytes())) {
                put_ptr(&mut part, o, index_at, base)?;
            }
        }
        put_u32(&mut part, PART_PANE, u32::try_from(pane_index).ok()?)?;
        out.extend_from_slice(&part);

        for (adds, v) in pane_adds.iter_mut().zip([name_at, pane_at, 0]) {
            adds.push(v);
        }
        for (adds, v) in part_adds.iter_mut().zip([name_at, part_at, 0]) {
            adds.push(v);
        }
    }
    for (d, adds) in [(&panes, &pane_adds), (&parts, &part_adds)] {
        for (k, add) in adds.iter().enumerate() {
            let mut table = layout.get(d.tables[k]..d.tables[k] + 8 * d.n)?.to_vec();
            for &v in add {
                // (a 0 is no pointer: the hashes' entries)
                let v = if v == 0 { 0 } else { base + v as u64 };
                table.extend_from_slice(&v.to_le_bytes());
            }
            let at = append(&mut out, &table, 8);
            put_ptr(&mut out, d.at + 8 * k, at, base)?;
        }
        put_u32(&mut out, d.at + 24, u32::try_from(d.n + adds[0].len()).ok()?)?;
    }
    // (the panes whose subtree ran to the end hold the new ones too)
    for &i in ancestors {
        let end_at = panes.item(layout, i)? + PANE_END;
        put_u32(&mut out, end_at, end)?;
    }
    let size = u32::try_from(out.len()).ok()?;
    put_u32(&mut out, FILE_SIZE, size)?;
    // (the string pool's chunk, `BFSI`: its size takes in what was appended)
    if let Some(pool) = out.windows(4).skip(0xac).position(|w| w == b"BFSI").map(|p| p + 0xac)
        && out.get(pool + 0x14..pool + 0x1e) == Some(b"StringPool".as_slice())
    {
        let start = u32_at(&out, pool + 4)?;
        put_u32(&mut out, pool + 8, size.checked_sub(start)?)?;
    }
    Some(out)
}

/// A made-up layout shaped as the game's, for tests: no game data.
#[cfg(test)]
pub(crate) fn synthetic() -> Vec<u8> {
    let mut b = vec![0u8; 0x300];
    b[..4].copy_from_slice(b"BFFH");
    let mut pane_tables: [Vec<usize>; 3] = Default::default();
    for (i, name) in PANES.iter().enumerate() {
        let name_at = append(&mut b, &[name.as_bytes(), b"\0"].concat(), 1);
        let mut rec = [0u8; PANE_SIZE];
        let end = if i < 3 { PANES.len() } else { i + 1 };
        put_u32(&mut rec, PANE_END, end as u32).unwrap();
        put_u32(&mut rec, PANE_Y, (-188.0 * i as f32).to_bits()).unwrap();
        rec[PANE_FLAGS] = 0x13;
        let rec_at = append(&mut b, &rec, 4);
        pane_tables[0].push(name_at);
        pane_tables[1].push(rec_at);
        pane_tables[2].push(0);
    }
    let name_at = append(&mut b, b"Pa_Button_04\0", 1);
    let index_at = append(&mut b, b"12\0", 1);
    let part_at = append(&mut b, &[0u8; 0xa0], 8);
    put_ptr(&mut b, part_at, part_at + 0x50, 0).unwrap();
    put_ptr(&mut b, part_at + 0x50, index_at, 0).unwrap();
    put_u32(&mut b, part_at + PART_PANE, 12).unwrap();
    let part_tables = [vec![name_at], vec![part_at], vec![0]];
    for (k, tables) in [(PANE_DICT, pane_tables), (PART_DICT, part_tables)] {
        let at = DICTS + 32 * k;
        for (i, table) in tables.iter().enumerate() {
            let bytes: Vec<u8> = table.iter().flat_map(|&v| (v as u64).to_le_bytes()).collect();
            let t = append(&mut b, &bytes, 8);
            put_ptr(&mut b, at + 8 * i, t, 0).unwrap();
        }
        put_u32(&mut b, at + 24, tables[0].len() as u32).unwrap();
    }
    let size = b.len() as u32;
    put_u32(&mut b, FILE_SIZE, size).unwrap();
    b
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pause_tab_copies_share_one_row_without_moving_the_original_parts() {
        let mut old = synthetic();
        let original = PANES.len() - 1;
        let panes = dict(&old, PANE_DICT, 0).unwrap();
        let parts = dict(&old, PART_DICT, 0).unwrap();
        let category = append(&mut old, b"Pa_Category_03\0", 1);
        put_ptr(&mut old, panes.tables[0] + original * 8, category, 0).unwrap();
        put_ptr(&mut old, parts.tables[0], category, 0).unwrap();
        let row = panes.item(&old, 4).unwrap();
        let source = panes.item(&old, original).unwrap();
        put_u32(&mut old, source + PANE_PARENT, 4).unwrap();
        put_u32(&mut old, row + PANE_PARENT, 2).unwrap();
        let size = old.len() as u32;
        put_u32(&mut old, FILE_SIZE, size).unwrap();

        let new = add_tabs(&old, 0).unwrap();
        let total = panes.n + 1 + TAB_NAMES.len();
        assert_eq!(u32_at(&new, panes.at + 24), Some(total as u32));
        assert_eq!(u32_at(&new, parts.at + 24), Some((parts.n + TAB_NAMES.len()) as u32));
        assert_eq!(old[source..source + PANE_SIZE], new[source..source + PANE_SIZE]);
        let item = |dict: &Dict, i| ptr_at(&new, ptr_at(&new, dict.at + 8, 0).unwrap() + 8 * i, 0).unwrap();
        let group = item(&panes, panes.n);
        assert_eq!(u32_at(&new, group + PANE_PARENT), Some(2));
        assert_eq!(u32_at(&new, group + PANE_END), Some(total as u32));
        for i in 0..TAB_NAMES.len() {
            let index = panes.n + 1 + i;
            let pane = item(&panes, index);
            assert_eq!(u32_at(&new, pane + PANE_PARENT), Some(panes.n as u32));
            assert_eq!(u32_at(&new, pane + PANE_END), Some((index + 1) as u32));
            assert_eq!(new[pane + PANE_FLAGS] & 1, 0);
            assert_eq!(u32_at(&new, item(&parts, parts.n + i) + PART_PANE), Some(index as u32));
        }
    }

    #[test]
    fn system_slots_keep_the_last_buttons_parent_when_an_inner_group_ends_earlier() {
        let mut old = synthetic();
        let panes = dict(&old, PANE_DICT, 0).unwrap();
        let last = panes.item(&old, panes.n - 1).unwrap();
        let inner = panes.item(&old, 2).unwrap();
        let element = panes.item(&old, 4).unwrap();
        put_u32(&mut old, inner + PANE_END, 4).unwrap();
        put_u32(&mut old, element + PANE_PARENT, 1).unwrap();
        put_u32(&mut old, element + PANE_END, panes.n as u32).unwrap();
        put_u32(&mut old, last + PANE_PARENT, 4).unwrap();
        let new = add_slots(&old, 0).unwrap();
        let added = dict(&new, PANE_DICT, 0).unwrap();
        for i in [0, 1, 4] {
            assert_eq!(u32_at(&new, added.item(&new, i).unwrap() + PANE_END), Some(added.n as u32));
        }
        assert_eq!(u32_at(&new, inner + PANE_END), Some(4));
        for i in panes.n..added.n {
            assert_eq!(u32_at(&new, added.item(&new, i).unwrap() + PANE_PARENT), Some(4));
        }
    }

    #[test]
    fn two_hidden_slots_follow_the_last_button() {
        let old = synthetic();
        let new = add_slots(&old, 0).expect("the known layout");
        assert_eq!(size_of(&new), Some(new.len()));
        let panes = dict(&new, PANE_DICT, 0).unwrap();
        let parts = dict(&new, PART_DICT, 0).unwrap();
        assert_eq!((panes.n, parts.n), (15, 3));
        for (slot, name) in NAMES.iter().enumerate() {
            let i = FIRST_PANE + slot;
            assert_eq!(panes.name(&new, i), Some(name.as_bytes()));
            assert_eq!(parts.name(&new, 1 + slot), Some(name.as_bytes()));
            let rec = panes.item(&new, i).unwrap();
            assert_eq!(f32_at(&new, rec + PANE_Y), Some(-188.0 * (12 + 1 + slot) as f32), "spaced as 03 and 04");
            assert_eq!(new[rec + PANE_FLAGS], 0x12, "hidden until a button takes it");
            assert_eq!(u32_at(&new, rec + PANE_PART), Some(((1 + slot as u32) << 16) | 0xffff));
            let part = parts.item(&new, 1 + slot).unwrap();
            assert_eq!(u32_at(&new, part + PART_PANE), Some(i as u32));
            assert_eq!(ptr_at(&new, part, 0), Some(part + 0x50), "its own offsets moved with it");
            let index = ptr_at(&new, part + 0x50, 0).unwrap();
            assert_eq!(str_at(&new, index), Some(i.to_string().as_bytes()));
        }
        let root = panes.item(&new, 0).unwrap();
        assert_eq!(u32_at(&new, root + PANE_END), Some(15));
        // (the old records are where they were)
        let old_panes = dict(&old, PANE_DICT, 0).unwrap();
        for i in 3..PANES.len() {
            let at = old_panes.item(&old, i).unwrap();
            assert_eq!(panes.item(&new, i), Some(at));
            assert_eq!(new[at..at + PANE_SIZE], old[at..at + PANE_SIZE]);
        }
    }

    #[test]
    fn a_loaded_layout_s_addresses_are_kept_as_addresses() {
        let (from, to) = (0x7f_0000_0000u64, 0x7f_1000_0000u64);
        // (the pointers as the game has them loaded at `from`: every one the made-up layout holds)
        let mut loaded = synthetic();
        let pointers: Vec<usize> = (0..loaded.len() / 8)
            .map(|i| 8 * i)
            .filter(|&o| ptr_at(&loaded, o, 0).is_some_and(|v| (0x300..loaded.len()).contains(&v)))
            .collect();
        for &o in &pointers {
            let v = ptr_at(&loaded, o, 0).unwrap();
            put_ptr(&mut loaded, o, v, from).unwrap();
        }
        rebase(&mut loaded, from, to);
        let new = add_slots(&loaded, to).expect("the known layout");
        let panes = dict(&new, PANE_DICT, to).unwrap();
        assert_eq!(panes.name(&new, FIRST_PANE + 1), Some(NAMES[1].as_bytes()));
        let part = dict(&new, PART_DICT, to).unwrap().item(&new, 1).unwrap();
        assert_eq!(ptr_at(&new, part, to), Some(part + 0x50));
    }

    #[test]
    fn another_layout_is_left_alone() {
        let mut other = synthetic();
        assert!(add_slots(&add_slots(&other, 0).unwrap(), 0).is_none(), "not twice");
        assert!(add_slots(&other[..other.len() - 1], 0).is_none(), "cut short");
        let at = dict(&other, PANE_DICT, 0).unwrap().tables[0];
        let name = ptr_at(&other, at, 0).unwrap();
        other[name] = b'X';
        assert!(add_slots(&other, 0).is_none());
        assert!(add_slots(b"SARC", 0).is_none());
    }
}
