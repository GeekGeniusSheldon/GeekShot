//! Polls where control can come round again.
//!
//! The lifter polls every edge to an address at or below its branch's (a back edge, as an address can tell it). Every
//! cycle of blocks has such an edge, so every loop polls; but so does an edge back that closes no loop, as a cold block's
//! placed after the code it returns to. [`polls_on_cycles`] polls on the edges that close one instead: those a walk
//! through the function, depth first, finds going back to a block it is still on its way from. Every cycle has one (the
//! way round comes back to the block of it the walk met first), a loop with one way in has no others than those to its
//! start, and code that runs once on its way through has none.
//!
//! Control can also come round through several functions that jump to each other. No such jump polled, so a round had
//! only the polls it met on its way, which may be ones this takes away. So the jumps poll instead: a tail call of an
//! entry at or below the function's own (every round of tail calls has one, as every cycle of blocks has an edge back),
//! and, as the IR writer makes them, every indirect jump (`llvm::Slim::loop_polls`).

use std::collections::HashSet;

use mir::{BlockId, Dest, Edge, Function, Term};

/// `f`'s polls put on the edges that close a cycle of its blocks, and on its tail calls of an entry at or below its own.
pub fn polls_on_cycles(f: &mut Function) {
    let entry = f.entry;
    let closing = closing(&f.succs(), f.start.0 as usize);
    for b in 0..f.block_count() {
        let keep = |e: &mut Edge| match e.to {
            Dest::Block(t) => e.poll = closing.contains(&(b, t.0 as usize)),
            Dest::Tail(t) => e.poll = t <= entry,
            _ => {}
        };
        match f.term_mut(BlockId(b as u32)) {
            Some(Term::Jump(e)) => keep(e),
            Some(Term::Branch { then, otherwise, .. }) => {
                keep(then);
                keep(otherwise);
            }
            Some(Term::Switch { cases, .. }) => cases.iter_mut().for_each(|(_, e)| keep(e)),
            _ => {}
        }
    }
}

/// The edges to a node on the way to their own, in a walk depth first from `start`, then from each node not met yet.
pub(crate) fn closing(succs: &[Vec<usize>], start: usize) -> HashSet<(usize, usize)> {
    let (mut met, mut on) = (vec![false; succs.len()], vec![false; succs.len()]);
    let mut closing = HashSet::new();
    for root in std::iter::once(start).chain(0..succs.len()) {
        if std::mem::replace(&mut met[root], true) {
            continue;
        }
        on[root] = true;
        let mut way = vec![(root, 0)];
        while let Some((v, next)) = way.last_mut() {
            let v = *v;
            let Some(&to) = succs[v].get(*next) else {
                on[v] = false;
                way.pop();
                continue;
            };
            *next += 1;
            if on[to] {
                closing.insert((v, to));
            } else if !std::mem::replace(&mut met[to], true) {
                on[to] = true;
                way.push((to, 0));
            }
        }
    }
    closing
}
