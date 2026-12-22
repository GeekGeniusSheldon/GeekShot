//! The memory of the game's ended particle effects, never past the end of its list. What was read of the game:
//! docs/dev/reference/particles.md#the-memory-of-ended-effects.
//!
//! The graphics card may still read an ended effect's memory, so the effect library puts each block on a list and frees
//! it later: one list a buffered frame (three), one being filled, and once an update the oldest is freed and the next
//! one is filled. A list holds 4,096 blocks, and the game adds one more without a check, past its end into the memory
//! after it. Nothing in the game bounds how many blocks end between two frees: an effect has several, and in one of its
//! modes the game frees nothing at all.
//!
//! The site `particles.ended` ([`on_ended`]) is the store itself, under the heap's own lock, so one block at a time
//! whichever threads end effects. A block past the end goes on the list to be filled next, which is always empty then
//! (it is the one freed last), so it is freed one turn later than it would have been, by the game itself. With that one
//! full too, the block stays taken for the session: memory lost, none overwritten. For every block of every player,
//! whether a mod raised the limit or not.

use std::sync::atomic::{AtomicBool, Ordering};

use game_sites::SiteCx;

use crate::layout::particles as at;

/// A block that no list had room for was said in the log (once a run).
static SAID: AtomicBool = AtomicBool::new(false);

/// `particles.ended` (an ended effect's block is about to be put on the list being filled; x19 the heap, x20 the block,
/// w9 the blocks on the list): non-zero leaves the game's own store out.
pub(crate) fn on_ended(cx: &mut SiteCx<'_, '_>) -> i32 {
    let g = cx.guest();
    if g.w(at::ENDED_COUNT_REG) < at::ENDED_ROOM {
        return 0;
    }
    if !put_on_next(g.x(at::ENDED_HEAP_REG), g.x(at::ENDED_BLOCK_REG)) && !SAID.swap(true, Ordering::Relaxed) {
        host_sys::log::warn(&format!(
            "game: more than {} blocks of ended particle effects at once: the rest are kept for this session",
            2 * at::ENDED_ROOM
        ));
    }
    1
}

/// Puts `block` on the list `heap` fills next, whether there was room. With two lists that one is freed next, too early
/// for the graphics card: then never.
fn put_on_next(heap: u64, block: u64) -> bool {
    let put = || {
        let (lists, fill) = (at::ENDED_LISTS_N.read(heap)?, at::ENDED_FILL.read(heap)?);
        if lists < 3 || fill >= lists {
            return None;
        }
        let next = u64::from((fill + 1) % lists);
        let count_at = at::ENDED_COUNTS.read_ptr(heap)?.checked_add(next * 4)?;
        let list = at::ENDED_LISTS.read_ptr(heap)?.checked_add(next * at::ENDED_LIST_SIZE)?;
        let count = at::ENDED_COUNT.read(count_at)?;
        if count >= at::ENDED_ROOM {
            return None;
        }
        let entries = at::ENDED_ENTRIES.read_ptr(list)?;
        // (the block first: a count without its block would be freed as whatever the list held)
        (crate::mem::write(entries, u64::from(count) * 8, block) && at::ENDED_COUNT.write(count_at, count + 1))
            .then_some(())
    };
    put().is_some()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::mem;
    use host_sys::fake;

    const HEAP: u64 = 0x4000_0000;
    const LISTS: u64 = 0x4000_1000;
    const COUNTS: u64 = 0x4000_2000;
    const ENTRIES: u64 = 0x4010_0000;
    const ROOM: u32 = at::ENDED_ROOM;
    /// One list's bytes, and a page after it that no block may reach.
    const STRIDE: u64 = ROOM as u64 * 8 + 0x1000;

    /// The game's heap as it is made: `n` lists, the first filled, the last freed next.
    fn heap(n: u8) {
        fake::reset();
        for a in [HEAP, LISTS, COUNTS] {
            fake::map(a, 0x1000);
        }
        fake::map(ENTRIES, usize::try_from(u64::from(n) * STRIDE).expect("small"));
        assert!(at::ENDED_LISTS.write(HEAP, LISTS) && at::ENDED_COUNTS.write(HEAP, COUNTS));
        assert!(at::ENDED_LISTS_N.write(HEAP, n) && at::ENDED_FILL.write(HEAP, 0u8) && FREE.write(HEAP, n - 1));
        for i in 0..u64::from(n) {
            assert!(at::ENDED_ENTRIES.write(LISTS + i * at::ENDED_LIST_SIZE, ENTRIES + i * STRIDE));
            assert!(mem::write_bytes(ENTRIES, i * STRIDE + u64::from(ROOM) * 8, &[0xaa; 0x1000]));
        }
    }

    /// The list freed next, the game's own field after the one being filled.
    const FREE: crate::mem::Field<u8> = crate::mem::Field::new(554);

    fn count(i: u64) -> u32 {
        at::ENDED_COUNT.read(COUNTS + i * 4).expect("mapped")
    }

    /// The game's own way of putting a block on the list (f_812bbdd0), with the site before its store.
    fn end(block: u64) {
        let fill = u64::from(at::ENDED_FILL.read(HEAP).expect("mapped"));
        let mut regs = guest::Ctx::zeroed();
        (regs.x[at::ENDED_HEAP_REG], regs.x[at::ENDED_BLOCK_REG]) = (HEAP, block);
        regs.x[at::ENDED_COUNT_REG] = u64::from(count(fill));
        if crate::engine::run_site("particles.ended", &mut regs) == 0 {
            assert!(mem::write(ENTRIES + fill * STRIDE, u64::from(count(fill)) * 8, block));
            assert!(at::ENDED_COUNT.write(COUNTS + fill * 4, count(fill) + 1));
        }
    }

    /// The game's own turn (f_812bbe40): the blocks it frees, then both lists move on by one.
    fn turn() -> Vec<u64> {
        let (n, i) = (at::ENDED_LISTS_N.read(HEAP).expect("mapped"), FREE.read(HEAP).expect("mapped"));
        let entry = |k: u32| mem::read(ENTRIES + u64::from(i) * STRIDE, u64::from(k) * 8).expect("mapped");
        let freed = (0..count(u64::from(i))).map(entry).collect();
        assert!(at::ENDED_COUNT.write(COUNTS + u64::from(i) * 4, 0u32));
        let fill = at::ENDED_FILL.read(HEAP).expect("mapped");
        assert!(at::ENDED_FILL.write(HEAP, (fill + 1) % n) && FREE.write(HEAP, (i + 1) % n));
        freed
    }

    /// Nothing was written after any list.
    fn untouched() {
        for i in 0..u64::from(at::ENDED_LISTS_N.read(HEAP).expect("mapped")) {
            let mut b = [0u8; 0x1000];
            assert!(mem::read_bytes(ENTRIES, i * STRIDE + u64::from(ROOM) * 8, &mut b));
            assert!(b.iter().all(|b| *b == 0xaa), "past the end of list {i}");
        }
    }

    const BLOCK: u64 = 0x5000_0000;

    #[test]
    fn a_block_past_the_end_is_freed_one_turn_later() {
        // (from each of the three lists, the last one's next is the first)
        for turns in 0..3 {
            heap(3);
            for _ in 0..turns {
                assert!(turn().is_empty());
            }
            let more = 5;
            for k in 0..u64::from(ROOM) + more {
                end(BLOCK + k);
            }
            untouched();
            assert!(turn().is_empty(), "never sooner than the game's own");
            // (a frame's own blocks go behind those already on the list)
            end(BLOCK - 1);
            assert_eq!(turn(), (0..u64::from(ROOM)).map(|k| BLOCK + k).collect::<Vec<_>>(), "the game's own list");
            let mut late: Vec<u64> = (0..more).map(|k| BLOCK + u64::from(ROOM) + k).collect();
            late.push(BLOCK - 1);
            assert_eq!(turn(), late, "one turn later, each once");
            assert!(turn().is_empty() && turn().is_empty(), "and nothing left");
        }
    }

    /// With no turn, however long: both lists fill, and the rest is kept, never written past the end.
    #[test]
    fn with_both_lists_full_a_block_is_kept() {
        heap(3);
        for k in 0..2 * u64::from(ROOM) + 3 {
            end(BLOCK + k);
        }
        untouched();
        assert_eq!((count(0), count(1), count(2)), (ROOM, ROOM, 0));
        let freed = [turn(), turn(), turn()].concat();
        assert_eq!(freed, (0..2 * u64::from(ROOM)).map(|k| BLOCK + k).collect::<Vec<_>>(), "all but the last three");
        end(BLOCK);
        assert_eq!([turn(), turn()].concat(), [BLOCK], "and it goes on as before");
    }

    /// With two lists the next one is the one freed next: too early, so nothing goes there.
    #[test]
    fn with_two_lists_nothing_is_freed_early() {
        heap(2);
        for k in 0..=u64::from(ROOM) {
            end(BLOCK + k);
        }
        untouched();
        assert_eq!((count(0), count(1)), (ROOM, 0));
    }

    #[test]
    fn a_heap_that_cannot_be_read_keeps_the_block() {
        heap(3);
        assert!(at::ENDED_COUNTS.write(HEAP, 0u64));
        assert!(!put_on_next(HEAP, BLOCK) && !put_on_next(0, BLOCK));
        heap(3);
        assert!(at::ENDED_FILL.write(HEAP, 7u8));
        assert!(!put_on_next(HEAP, BLOCK), "a list that is not there");
    }
}
