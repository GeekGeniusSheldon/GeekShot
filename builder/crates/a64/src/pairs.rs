//! The address an ADRP and an ADD make together, found from the ADRP along the code's own ways: a compiler may put the
//! two far apart (scheduled, or the page made once ahead of a loop or a call and kept in a callee-saved register).

use crate::{Flow, Insn, Reg, decode};
use std::collections::{BTreeSet, HashSet};

/// The most instructions one search follows (a long function; a chain of tail calls ends here at the latest).
const WALK_LIMIT: usize = 1 << 16;

/// The immediates the code after `pc` adds to `page`, the register an ADRP at `pc` wrote: those of every `add xd,
/// <page>, #imm` reached with the register still as the ADRP left it. The search follows both ways of a conditional
/// branch and the target of a B, goes on after a call when the register is one a call keeps (X19 to X29) and after a
/// system call when it is none the kernel answers in (X0 to X7), and ends where the register is written, at a return, a
/// jump through a register (so an ADD past a switch is not seen), a trap, and where `word` has no code. None for XZR:
/// an ADD reads SP by that number.
pub fn page_adds(pc: u64, page: Reg, word: impl Fn(u64) -> Option<u32>) -> BTreeSet<u64> {
    let mut found = BTreeSet::new();
    if page.0 == 31 {
        return found;
    }
    let mut seen = HashSet::new();
    let mut todo = vec![pc.wrapping_add(4)];
    while let Some(pc) = todo.pop() {
        if seen.len() >= WALK_LIMIT {
            break;
        }
        if !seen.insert(pc) {
            continue;
        }
        let Some(insn) = word(pc).and_then(decode) else { continue };
        if let Insn::AddSubImm { sf: true, sub: false, setflags: false, rn, imm12, shift12, .. } = insn
            && rn == page
        {
            found.insert(u64::from(imm12) << if shift12 { 12 } else { 0 });
        }
        if insn.writes(page.0) {
            continue;
        }
        let (next, to) = (pc.wrapping_add(4), |offset: i64| pc.wrapping_add_signed(offset));
        match insn.flow() {
            Flow::Next => todo.push(next),
            Flow::Svc if page.0 > 7 => todo.push(next),
            Flow::Jump { offset } => todo.push(to(offset)),
            Flow::CondJump { offset } => todo.extend([to(offset), next]),
            Flow::Call { .. } | Flow::CallReg if matches!(page.0, 19..=29) => todo.push(next),
            Flow::Svc | Flow::Call { .. } | Flow::CallReg | Flow::JumpReg | Flow::Return | Flow::Trap => {}
        }
    }
    found
}

#[cfg(test)]
mod tests {
    use super::*;

    const NOP: u32 = 0xd503_201f;
    const RET: u32 = 0xd65f_03c0;
    const BL: u32 = 0x9400_0010; // bl +0x40
    const SVC: u32 = 0xd400_0581; // svc #0x2c

    /// `add x0, x<n>, #imm`.
    fn add(n: u32, imm: u32) -> u32 {
        0x9100_0000 | imm << 10 | n << 5
    }

    /// What is added to X`page` in `code`, which follows its ADRP.
    fn adds(page: u8, code: &[u32]) -> Vec<u64> {
        let word = |pc: u64| code.get(usize::try_from(pc / 4).ok()?.checked_sub(1)?).copied();
        page_adds(0, Reg(page), word).into_iter().collect()
    }

    #[test]
    fn a_system_call_loses_the_registers_it_answers_in() {
        for page in 0..8 {
            assert_eq!(adds(page, &[SVC, add(page.into(), 0x10), RET]), [], "x{page}");
        }
        assert_eq!(adds(8, &[SVC, add(8, 0x10), RET]), [0x10]);
        assert_eq!(adds(19, &[SVC, add(19, 0x10), RET]), [0x10]);
    }

    #[test]
    fn the_adds_the_page_reaches() {
        assert_eq!(adds(8, &[NOP, NOP, NOP, NOP, NOP, add(8, 0x10), add(9, 0x20), RET]), [0x10]);
        assert_eq!(adds(8, &[add(8, 0x10), add(8, 0x20), RET, add(8, 0x30)]), [0x10, 0x20], "one page, two adds");
        // (add x8, x8, #0x10: the page gone after it)
        assert_eq!(adds(8, &[add(8, 0x10) | 8, add(8, 0x20)]), [0x10]);
        // (mov x8, #0)
        assert_eq!(adds(8, &[0xd280_0008, add(8, 0x10)]), []);
        // (a call keeps X21 and not X8: BL, then blr x9)
        for call in [BL, 0xd63f_0120] {
            for kept in [19, 21, 29] {
                assert_eq!(adds(kept, &[call, add(kept.into(), 0x10)]), [0x10], "x{kept}");
            }
            for lost in [0, 8, 9, 18, 30] {
                assert_eq!(adds(lost, &[call, add(lost.into(), 0x10)]), [], "x{lost}");
            }
        }
        // (adrp xzr, then add x0, sp, #0x10; add x0, x8, #0x10, lsl #12)
        assert_eq!(adds(31, &[add(31, 0x10)]), []);
        assert_eq!(adds(8, &[add(8, 0x10) | 1 << 22, RET]), [0x1_0000]);
        // (cbz x0, +0xc: both ways; b +0x8: over a ret; b -0x4: a loop, which ends)
        assert_eq!(adds(8, &[0xb400_0060, add(8, 0x10), RET, add(8, 0x20), RET]), [0x10, 0x20]);
        assert_eq!(adds(8, &[0x1400_0002, RET, add(8, 0x10), 0x17ff_ffff]), [0x10]);
        // (sub, adds, a 32-bit add: no address; br x3 and a word that is no instruction end the way)
        assert_eq!(adds(8, &[0xd100_4100, 0xb100_4100, 0x1100_4100, RET]), []);
        assert_eq!(adds(21, &[0xd61f_0060, add(21, 0x10)]), []);
        assert_eq!(adds(8, &[0, add(8, 0x10)]), []);
    }
}
