//! Preparing the System Guide for a launch. Every write targets a resource file before it is loaded.
//!
//! The Builder records native pane offsets in action order. A layout moves those panes instead of borrowing another
//! action's text or writing into a live message table. The two outputs travel together until the file loader accepts them.

use crate::base::Base;

const ROWS: usize = 16;
const SECONDARY_OWNERS: [usize; 2] = [0, 5]; // Confirm/Dash, Rotate Camera/Reset Camera.
const STRIPS: usize = 11;
const SOLVER_STRIPS: usize = 12;
const TEXTURES: usize = 5;
const PANE_BYTES: u32 = 0x44;
const X: u32 = 0x1c;
const Y: u32 = 0x20;
const HEIGHT: u32 = 0x30;
const HIDDEN_Y: f32 = 10_000.0;
const SECONDARY_DROP: f32 = 100.0;
// The two nested native text panes have different centres relative to their action row.
// Moving the owning row keeps the game's action-text target and places its text in the destination column.
const PRIMARY_TEXT_CENTRE: [f32; 2] = [-268.0 + 168.0, 268.0 - 170.0];
const SECONDARY_TEXT_CENTRE: [f32; 2] = [-28.0, 28.0];
const PRIMARY_HALF_WIDTH: f32 = 442.0 / 2.0;
const SECONDARY_HALF_WIDTH: f32 = 530.0 / 2.0;

/// Output filled by the native startup Guide solver, with the shape of `PgStartupPlacement`.
#[repr(C)]
#[derive(Default)]
pub struct Placement {
    row_y: [f32; ROWS],
    strip_y: [f32; SOLVER_STRIPS],
    strip_h: [f32; SOLVER_STRIPS],
    row_side: [i8; ROWS],
}

struct Read<'a>(&'a [u8]);

impl<'a> Read<'a> {
    fn take(&mut self, size: usize) -> Option<&'a [u8]> {
        let (head, tail) = self.0.split_at_checked(size)?;
        self.0 = tail;
        Some(head)
    }

    fn word(&mut self) -> Option<u32> {
        Some(u32::from_le_bytes(self.take(4)?.try_into().ok()?))
    }
}

#[derive(Clone, Copy)]
struct Row {
    offset: u32,
    parent_x: f32,
    parent_y: f32,
}

struct Copy {
    rows: [Row; ROWS + SECONDARY_OWNERS.len()],
    strips: [u32; STRIPS],
}

struct Texture {
    offset: u32,
    gobs: i32,
    length: usize,
}

struct Write {
    offset: u32,
    data: Vec<u8>,
}

impl Write {
    fn float(offset: u32, value: f32) -> Self {
        Self { offset, data: value.to_le_bytes().into() }
    }

    fn fits(&self, base: &Base) -> bool {
        base.contains(u64::from(self.offset), self.data.len() as u64)
    }
}

/// Layout and texture writes for one resolved startup binding table.
pub struct PreparedGuide {
    layout: Vec<Write>,
    textures: Vec<Write>,
}

impl PreparedGuide {
    /// Build both resources from the same binding table. The caller can use the game's Guide if either is unavailable.
    pub fn prepare(
        metadata: &[u8],
        layout: &Base,
        textures: &Base,
        solve: impl FnOnce(&mut Placement, [&mut [u8]; TEXTURES], [i32; TEXTURES]) -> bool,
    ) -> Option<Self> {
        let assets = Assets::read(metadata, layout, textures)?;
        let mut placement = Placement::default();
        let mut pictures = Vec::with_capacity(TEXTURES);
        for t in &assets.textures {
            let mut data = Vec::new();
            // (no wait at the commit limit: refused, the game's own Guide is the fallback)
            host_sys::alloc::no_wait(|| data.try_reserve_exact(t.length)).ok()?;
            data.resize(t.length, 0);
            pictures.push(Write { offset: t.offset, data });
        }
        let gobs: [i32; TEXTURES] = std::array::from_fn(|t| assets.textures[t].gobs);
        let [a, b, c, d, e] = pictures.as_mut_slice() else { return None };
        if !solve(&mut placement, [&mut a.data, &mut b.data, &mut c.data, &mut d.data, &mut e.data], gobs) {
            return None;
        }
        let rows = assets.position(layout, &placement)?;
        Some(Self { layout: rows, textures: pictures })
    }

    /// Layout runs to append after the standard prompt layout writes.
    pub fn layout_runs(&self) -> impl ExactSizeIterator<Item = (u32, &[u8])> {
        self.layout.iter().map(|w| (w.offset, w.data.as_slice()))
    }

    /// Five line textures to append after the controller artwork.
    pub fn texture_runs(&self) -> impl ExactSizeIterator<Item = (u32, &[u8])> {
        self.textures.iter().map(|w| (w.offset, w.data.as_slice()))
    }

    /// The bytes this Guide owns for the session. Other prompt writes can continue around them.
    pub fn intersects(&self, layout: bool, offset: u32, length: u32) -> bool {
        let (start, end) = (u64::from(offset), u64::from(offset) + u64::from(length));
        let runs = if layout { &self.layout } else { &self.textures };
        length != 0
            && runs.iter().any(|run| {
                let at = u64::from(run.offset);
                start < at + run.data.len() as u64 && at < end
            })
    }
}

struct Assets {
    textures: [Texture; TEXTURES],
    copies: Vec<Copy>,
    flatten: Vec<Write>,
}

impl Assets {
    fn read(metadata: &[u8], layout: &Base, textures: &Base) -> Option<Self> {
        let mut data = Read(metadata);
        (data.take(8)? == b"HPGD\x04\0\0\0").then_some(())?;
        let mut targets = Vec::<Texture>::with_capacity(TEXTURES);
        for _ in 0..TEXTURES {
            let offset = data.word()?;
            let size = data.word()?;
            let flags = data.word()?;
            let gobs = flags as usize;
            if size != (1555 | (1511 << 16)) || !matches!(gobs, 1 | 2 | 4 | 8 | 16 | 32) {
                return None;
            }
            let length = 1555_usize.div_ceil(4).div_ceil(8) * 1511_usize.div_ceil(4).div_ceil(8 * gobs) * gobs * 512;
            if !textures.contains(u64::from(offset), length as u64)
                || targets.iter().any(|t| {
                    let (a, b) = (u64::from(offset), u64::from(t.offset));
                    a < b + t.length as u64 && b < a + length as u64
                })
            {
                return None;
            }
            targets.push(Texture { offset, length, gobs: gobs as i32 });
        }
        let count = data.word()?;
        if !(1..=8).contains(&count) {
            return None;
        }
        let mut previous_end = 0;
        let mut copies = Vec::with_capacity(count as usize);
        for _ in 0..count {
            let first = data.word()?;
            let last = data.word()?;
            if first < previous_end || first >= last || u64::from(last) > layout.size {
                return None;
            }
            previous_end = last;
            let mut offsets = Vec::with_capacity(ROWS + SECONDARY_OWNERS.len() + STRIPS);
            let mut pane = |at: u32| {
                let valid = at >= first
                    && at.checked_add(PANE_BYTES)? <= last
                    && !offsets.contains(&at)
                    && layout.contains(u64::from(at), u64::from(PANE_BYTES));
                valid.then(|| offsets.push(at))
            };
            let mut rows = Vec::with_capacity(ROWS + SECONDARY_OWNERS.len());
            for _ in 0..ROWS + SECONDARY_OWNERS.len() {
                let offset = data.word()?;
                pane(offset)?;
                let parent_x = f32::from_bits(data.word()?);
                let parent_y = f32::from_bits(data.word()?);
                if !parent_x.is_finite() || !parent_y.is_finite() || data.word()? >> 16 != 0 {
                    return None;
                }
                rows.push(Row { offset, parent_x, parent_y });
            }
            let mut strips = [0; STRIPS];
            for off in &mut strips {
                *off = data.word()?;
                pane(*off)?;
            }
            copies.push(Copy { rows: rows.try_into().ok()?, strips });
        }
        let count = data.word()? as usize;
        if count > data.0.len() / 9 {
            return None;
        }
        let mut flatten = Vec::with_capacity(count);
        let mut previous_end = 0;
        for _ in 0..count {
            let offset = data.word()?;
            let size = data.word()?;
            if size == 0 || offset < previous_end || !layout.contains(u64::from(offset), u64::from(size)) {
                return None;
            }
            previous_end = offset.checked_add(size)?;
            flatten.push(Write { offset, data: data.take(size as usize)?.to_vec() });
        }
        data.0.is_empty().then_some(())?;
        Some(Self { textures: targets.try_into().ok()?, copies, flatten })
    }

    fn x_after_flatten(&self, base: &Base, row: Row) -> Option<f32> {
        let offset = row.offset + X;
        let mut data = [0; 4];
        base.at(u64::from(offset), &mut data).then_some(())?;
        for write in &self.flatten {
            let start = offset.max(write.offset);
            let end = (offset + 4).min(write.offset + write.data.len() as u32);
            if start < end {
                data[(start - offset) as usize..(end - offset) as usize]
                    .copy_from_slice(&write.data[(start - write.offset) as usize..(end - write.offset) as usize]);
            }
        }
        let x = f32::from_le_bytes(data) + row.parent_x;
        x.is_finite().then_some(x)
    }

    fn position(mut self, base: &Base, placement: &Placement) -> Option<Vec<Write>> {
        let mut moves = Vec::new();
        for copy in &self.copies {
            for (index, &row) in copy.rows.iter().enumerate() {
                let owner = if index < ROWS { index } else { SECONDARY_OWNERS[index - ROWS] };
                let side = placement.row_side[owner];
                let drop = if index < ROWS { 0.0 } else { SECONDARY_DROP };
                let y = match side {
                    -1 => HIDDEN_Y,
                    0 | 1 => {
                        let x = self.x_after_flatten(base, row)?;
                        let original_side = usize::from(x > 0.0);
                        let side = side as usize;
                        let column_x = if side == 0 { -x.abs() } else { x.abs() };
                        let (centres, half) = if index < ROWS {
                            (PRIMARY_TEXT_CENTRE, PRIMARY_HALF_WIDTH)
                        } else {
                            (SECONDARY_TEXT_CENTRE, SECONDARY_HALF_WIDTH)
                        };
                        let inside_column = match (original_side, side) {
                            (1, 0) => -half,
                            (0, 1) => half,
                            _ => 0.0,
                        };
                        let moved_x = column_x + inside_column + centres[side] - centres[original_side];
                        moves.push(Write::float(row.offset + X, moved_x - row.parent_x));
                        placement.row_y[owner] - drop
                    }
                    _ => return None,
                };
                moves.push(Write::float(row.offset + Y, y - row.parent_y));
            }
            for (i, &offset) in copy.strips.iter().enumerate() {
                let height = placement.strip_h[i];
                let y = if height > 0.0 { placement.strip_y[i] } else { HIDDEN_Y };
                moves.push(Write::float(offset + Y, y));
                moves.push(Write::float(offset + HEIGHT, height));
            }
        }
        if moves.iter().any(|w| !w.fits(base)) {
            return None;
        }
        self.flatten.extend(moves);
        Some(self.flatten)
    }
}
