//! A mod's coat over whatever faces the sky (`game.h`'s `game_coat`), as the API's `gfx.coat` publishes it: how much of
//! it lies, its colour, and the shelter map (`api::services::coat`). The renderer (`gpu/vk/vk_coat.cpp`) takes a copy once a
//! present, under the lock it is published under: nothing of it is shared after the call.

use core::ffi::c_int;
use std::sync::{Mutex, PoisonError};

use api::services::coat::{CELL, SIDE};
use api::services::host::{CoatDraw, CoatSink, Shelter};

/// The shelter map's cells a side.
pub const GAME_COAT_SIDE: u32 = 128;
const _: () = assert!(GAME_COAT_SIDE as usize == SIDE);

/// `GameCoat` of `game.h`: a coat over what faces the sky.
#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct GameCoat {
    /// Changes with the shelter map alone, 0 before there is one.
    shelter_generation: u64,
    /// How much lies, 0 (none) to 1.
    amount: f32,
    /// Its colour, linear.
    color: [f32; 3],
    /// The place of the shelter map's first cell's corner, and the height its heights are from.
    shelter_corner: [f32; 3],
    /// Metres a cell.
    shelter_cell: f32,
}

/// The shelter map's half floats: `GAME_COAT_SIDE` rows of as many cells, four each.
const HALVES: usize = 4 * SIDE * SIDE;

struct Published {
    coat: GameCoat,
    /// As `game_coat` hands it out, `HALVES` long, or empty before there is one.
    shelter: Vec<u16>,
}

static COAT: Mutex<Option<Published>> = Mutex::new(None);

/// A float as a half (rounded to the nearest; past its range, its end), for a height or a share: no NaN comes here.
fn half(v: f32) -> u16 {
    let sign = if v.is_sign_negative() { 0x8000 } else { 0 };
    let a = v.abs().min(65504.0);
    if a < 6.103_515_6e-5 {
        return sign | (a * 16_777_216.0).round() as u16;
    }
    let bits = a.to_bits() + 0x1000;
    sign | ((bits >> 13) - (112 << 10)).min(0x7bff) as u16
}

fn next(before: Option<Published>, draw: &CoatDraw, shelter: Option<&Shelter>) -> Published {
    let was = before.as_ref().map(|p| p.coat);
    // (a map of another size is none)
    let shelter = shelter.filter(|s| s.cells.len() == SIDE * SIDE);
    let cells = match shelter {
        Some(s) => s.cells.iter().flatten().map(|v| half(*v)).collect(),
        None => before.map(|p| p.shelter).unwrap_or_default(),
    };
    let coat = GameCoat {
        shelter_generation: was.map_or(0, |w| w.shelter_generation) + u64::from(shelter.is_some()),
        amount: draw.amount,
        color: draw.color,
        shelter_corner: shelter.map_or(was.map_or([0.0; 3], |w| w.shelter_corner), |s| s.corner),
        shelter_cell: CELL,
    };
    Published { coat, shelter: cells }
}

/// The coat to draw, copied into `coat`; and its shelter map into `shelter`, when it is not the one of `have` (a
/// `shelter_generation`, 0 for none): `GAME_COAT_SIDE` rows (along z) of as many cells (along x), four half floats each: the
/// height of what is over the cell, the water's, how sure of both (0 to 1), 0. 0 while no mod ever had a coat (nothing is
/// written), 1 with the coat, 2 with the coat and the map. Any thread.
///
/// # Safety
///
/// `coat` points at one writable `GameCoat`; `shelter` is null (no map is wanted) or points at 4 * `GAME_COAT_SIDE` *
/// `GAME_COAT_SIDE` writable half floats.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn game_coat(coat: *mut GameCoat, have: u64, shelter: *mut u16) -> c_int {
    let g = COAT.lock().unwrap_or_else(PoisonError::into_inner);
    let Some(p) = g.as_ref().filter(|_| !coat.is_null()) else { return 0 };
    // SAFETY: the caller's coat, writable.
    unsafe { coat.write(p.coat) };
    if shelter.is_null() || p.coat.shelter_generation == have || p.shelter.len() != HALVES {
        return 1;
    }
    // SAFETY: the caller's map, writable for HALVES, which is this one's length.
    unsafe { core::ptr::copy_nonoverlapping(p.shelter.as_ptr(), shelter, HALVES) };
    2
}

/// The coat service's sink.
#[derive(Debug, Default, Clone, Copy)]
pub struct Sink;

impl CoatSink for Sink {
    fn publish(&self, coat: &CoatDraw, shelter: Option<Shelter>) {
        let mut g = COAT.lock().unwrap_or_else(PoisonError::into_inner);
        *g = Some(next(g.take(), coat, shelter.as_ref()));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn halves() {
        for (v, h) in [
            (0.0, 0),
            (1.0, 0x3c00),
            (-2.0, 0xc000),
            (0.5, 0x3800),
            (65504.0, 0x7bff),
            (1e9, 0x7bff),
            (-1000.0, 0xe3d0),
        ] {
            assert_eq!(half(v), h, "{v}");
        }
        assert_eq!(half(1.0 + 1.0 / 2048.0 + 1e-4), 0x3c01, "rounded to the nearest");
        assert_eq!(half(6.0e-8), 1);
    }

    #[test]
    fn the_map_stays_while_the_amount_moves() {
        let draw = CoatDraw { amount: 0.25, color: [1.0, 0.5, 0.0] };
        let first = next(None, &draw, None);
        assert_eq!((first.coat.shelter_generation, first.shelter.len()), (0, 0));
        let map = Shelter { corner: [16.0, 0.0, -32.0], cells: vec![[1.0, -2.0, 0.5, 0.0]; SIDE * SIDE] };
        let a = next(Some(first), &draw, Some(&map));
        assert_eq!(a.coat.shelter_generation, 1);
        let b = next(Some(a), &CoatDraw { amount: 0.5, ..draw }, None);
        assert_eq!((b.coat.shelter_generation, b.coat.amount), (1, 0.5));
        assert_eq!(b.coat.shelter_corner, [16.0, 0.0, -32.0]);
        assert_eq!((b.shelter.len(), &b.shelter[..4]), (HALVES, &[0x3c00, 0xc000, 0x3800, 0][..]));
    }

    /// The renderer's side: a copy of its own, which what is published after leaves alone, and the map only when it is new.
    #[test]
    fn a_reader_has_a_copy_of_its_own() {
        let draw = CoatDraw { amount: 1.0, color: [1.0; 3] };
        let map = |h: f32| Shelter { corner: [h; 3], cells: vec![[h, 0.0, 1.0, 0.0]; SIDE * SIDE] };
        let mut coat = next(None, &CoatDraw { amount: 0.0, ..draw }, None).coat;
        let mut cells = vec![7u16; HALVES];
        // SAFETY: a coat and HALVES half floats, writable, or null.
        let mut read = |have, wanted| unsafe {
            let to = if wanted { cells.as_mut_ptr() } else { core::ptr::null_mut() };
            (game_coat(&raw mut coat, have, to), coat, cells[0])
        };
        assert_eq!(read(0, true).0, 0, "no coat yet");
        Sink.publish(&draw, Some(map(1.0)));
        assert_eq!(read(0, false).0, 1, "no map wanted");
        let (told, a, first) = read(0, true);
        assert_eq!((told, a.shelter_corner, first), (2, [1.0; 3], 0x3c00));
        for h in [2.0, 0.5, 2.0] {
            Sink.publish(&draw, Some(map(h)));
        }
        assert_eq!(a.shelter_corner, [1.0; 3]);
        let (told, b, now) = read(a.shelter_generation, true);
        assert_eq!((told, b.shelter_corner, now), (2, [2.0; 3], 0x4000));
        assert_eq!(read(b.shelter_generation, true).0, 1, "the map it has");
    }
}
