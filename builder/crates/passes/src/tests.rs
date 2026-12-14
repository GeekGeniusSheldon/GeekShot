//! The passes on functions lowered from assembled instructions (none from the game).

use super::*;
use mir::{BinOp, Dest, Edge, Function, Loc, Op, Space, Term, Type};

const PC: u64 = 0x8000_0000;
const STR_X1_X0: u32 = 0xf900_0001; // str x1, [x0]
const STR_X2_X0_8: u32 = 0xf900_0402; // str x2, [x0, #8]
const STR_X1_X0_4096: u32 = 0xf908_0001; // str x1, [x0, #4096]
const ADD_X0_1: u32 = 0x9100_0400; // add x0, x0, #1
const STLR_X1_X0: u32 = 0xc89f_fc01; // stlr x1, [x0]
const STR_X1_SP: u32 = 0xf900_03e1; // str x1, [sp]

/// One block of these words (a `None` is a call), then a return.
fn lowered(words: &[Option<u32>]) -> Function {
    let mut f = Function::new(PC);
    let b = f.start;
    for (i, w) in words.iter().enumerate() {
        match w {
            Some(w) => {
                let insn = a64::decode(*w).expect("an instruction");
                sem::lower(&mut f, b, PC + 4 * i as u64, &insn).expect("lowered");
            }
            None => {
                f.push(b, Op::Call { target: PC + 0x1000 });
            }
        }
    }
    f.terminate(b, Term::Return);
    f
}

/// Each mark's size, in order.
fn marks(f: &Function) -> Vec<u32> {
    f.block(f.start)
        .insts
        .iter()
        .filter_map(|&v| match f.inst(v).op {
            Op::Mark { bytes, .. } => Some(bytes),
            _ => None,
        })
        .collect()
}

#[test]
fn stores_through_one_register_share_a_mark_over_their_span() {
    let mut f = lowered(&[Some(STR_X1_X0), Some(STR_X2_X0_8)]);
    assert_eq!(marks(&f), [8, 8]);
    let st = share_marks(&mut f);
    f.verify().unwrap();
    assert_eq!(marks(&f), [16], "{f}");
    assert_eq!(st, MarkStats { stores: 2, groups: 1, grouped: 2 });
}

#[test]
fn a_pair_s_store_shares_its_mark_with_the_others() {
    const STP_X1_X2_X0_16: u32 = 0xa901_0801; // stp x1, x2, [x0, #16]
    let mut f = lowered(&[Some(STR_X1_X0), Some(STP_X1_X2_X0_16)]);
    assert_eq!(marks(&f), [8, 16]);
    let st = share_marks(&mut f);
    f.verify().unwrap();
    assert_eq!(marks(&f), [32], "{f}");
    assert_eq!(st, MarkStats { stores: 2, groups: 1, grouped: 2 });
    // (an ordered store before the pair keeps its own mark, the pair alone keeps its own)
    let mut f = lowered(&[Some(STLR_X1_X0), Some(STP_X1_X2_X0_16)]);
    share_marks(&mut f);
    f.verify().unwrap();
    assert_eq!(marks(&f), [8, 16], "{f}");
}

#[test]
fn a_pair_s_store_into_the_frame_drops_its_mark() {
    const SUB_SP_SP_64: u32 = 0xd101_03ff; // sub sp, sp, #64
    const ADD_X0_SP_16: u32 = 0x9100_43e0; // add x0, sp, #16
    const STP_X1_X2_X0: u32 = 0xa900_0801; // stp x1, x2, [x0]
    let mut f = lowered(&[Some(SUB_SP_SP_64), Some(ADD_X0_SP_16), Some(STP_X1_X2_X0)]);
    assert_eq!(marks(&f), [16]);
    share_marks(&mut f);
    f.verify().unwrap();
    assert!(marks(&f).is_empty(), "the pair's mark in the block's own frame is left: {f}");
    // (its second store past the frame's end: the pair's whole span is checked, so it keeps its mark)
    const ADD_X0_SP_56: u32 = 0x9100_e3e0; // add x0, sp, #56
    let mut f = lowered(&[Some(SUB_SP_SP_64), Some(ADD_X0_SP_56), Some(STP_X1_X2_X0)]);
    share_marks(&mut f);
    f.verify().unwrap();
    assert_eq!(marks(&f), [16], "the pair's mark past the frame's end is dropped: {f}");
}

#[test]
fn the_register_written_between_ends_the_group() {
    let mut f = lowered(&[Some(STR_X1_X0), Some(ADD_X0_1), Some(STR_X2_X0_8)]);
    share_marks(&mut f);
    f.verify().unwrap();
    assert_eq!(marks(&f), [8, 8], "{f}");
}

#[test]
fn a_register_s_old_value_used_after_its_write_marks_from_itself() {
    // (x0's value A stored through, x0 written, its new value B stored through, then A again (forwarded, as `mov x1,
    // x0` before the write would leave it): A's stores share a mark from A, B's keeps its own; none from B covers A's)
    let mut f = Function::new(PC);
    let b = f.start;
    let store = |f: &mut Function, addr: mir::Value| {
        let x = f.push(b, Op::Get(Loc::X(1)));
        f.push(b, Op::Store { addr, value: x, space: mir::Space::Guest, order: None });
        f.push(b, Op::Mark { addr, bytes: 8 });
    };
    let a = f.push(b, Op::Get(Loc::X(0)));
    store(&mut f, a);
    let k = f.push(b, Op::Const { ty: Type::I64, value: 0x10_0000 });
    let moved = f.push(b, Op::Bin(BinOp::Add, a, k));
    f.push(b, Op::Set(Loc::X(0), moved));
    let bb = f.push(b, Op::Get(Loc::X(0)));
    store(&mut f, bb);
    let eight = f.push(b, Op::Const { ty: Type::I64, value: 8 });
    let a8 = f.push(b, Op::Bin(BinOp::Add, a, eight));
    store(&mut f, a8);
    f.terminate(b, Term::Return);
    f.verify().unwrap();
    share_marks(&mut f);
    f.verify().unwrap();
    let bases: Vec<(mir::Value, u32)> = f
        .block(b)
        .insts
        .iter()
        .filter_map(|&v| match f.inst(v).op {
            Op::Mark { addr, bytes } => Some((addr, bytes)),
            _ => None,
        })
        .collect();
    assert!(bases.contains(&(a, 16)), "A's two stores share a mark from A: {f}");
    assert!(bases.contains(&(bb, 8)), "B's keeps its own: {f}");
    assert_eq!(bases.len(), 2, "{f}");
}

#[test]
fn a_call_between_ends_the_run() {
    let mut f = lowered(&[Some(STR_X1_X0), None, Some(STR_X2_X0_8)]);
    share_marks(&mut f);
    assert_eq!(marks(&f), [8, 8], "{f}");
}

#[test]
fn a_span_over_4_kb_keeps_its_marks() {
    let mut f = lowered(&[Some(STR_X1_X0), Some(STR_X1_X0_4096)]);
    share_marks(&mut f);
    assert_eq!(marks(&f), [8, 8], "{f}");
}

#[test]
fn atomic_stores_keep_their_own_marks_and_sp_stores_have_none() {
    let mut f = lowered(&[Some(STR_X1_X0), Some(STLR_X1_X0), Some(STR_X2_X0_8), Some(STR_X1_SP)]);
    share_marks(&mut f);
    f.verify().unwrap();
    // (the STLR ends the run: x0's first store alone before it, the third after)
    assert_eq!(marks(&f), [8, 8, 8], "{f}");
}

#[test]
fn the_shared_mark_goes_before_the_block_s_end_and_before_a_branch() {
    let mut f = lowered(&[Some(STR_X2_X0_8), Some(STR_X1_X0)]);
    share_marks(&mut f);
    f.verify().unwrap();
    let last = *f.block(f.start).insts.last().unwrap();
    assert!(matches!(f.inst(last).op, Op::Mark { bytes: 16, .. }), "{f}");
}

const ADDS_X0_X0_1: u32 = 0xb100_0400; // adds x0, x0, #1
const ADD_X1_X0_1: u32 = 0x9100_0401; // add x1, x0, #1

fn count(f: &Function, pred: impl Fn(&Op) -> bool) -> usize {
    f.blocks().map(|(_, b)| b.insts.iter().filter(|&&v| pred(&f.inst(v).op)).count()).sum()
}

#[test]
fn a_signed_condition_of_a_compare_in_its_block_is_the_operands_compared() {
    const CMP_X0_X1: u32 = 0xeb01_001f; // cmp x0, x1
    const CSET_X2_GE: u32 = 0x9a9f_b7e2; // cset x2, ge
    const CCMP_X0_X1: u32 = 0xfa41_0000; // ccmp x0, x1, #0, eq
    let mut f = lowered(&[Some(CMP_X0_X1), Some(CSET_X2_GE)]);
    simplify(&mut f);
    f.verify().unwrap();
    let sge = |f: &Function| {
        count(f, |op| match *op {
            Op::Cmp(mir::Pred::Sge, a, b) => {
                matches!(f.inst(a).op, Op::Get(mir::Loc::X(0))) && matches!(f.inst(b).op, Op::Get(mir::Loc::X(1)))
            }
            _ => false,
        })
    };
    assert_eq!(sge(&f), 1, "{f}");
    // (a CCMP's flags are chosen by its condition: its GE stays the flags' formula)
    let mut f = lowered(&[Some(CMP_X0_X1), Some(CCMP_X0_X1), Some(CSET_X2_GE)]);
    simplify(&mut f);
    f.verify().unwrap();
    assert_eq!(count(&f, |op| matches!(op, Op::Cmp(mir::Pred::Sge, ..))), 0, "{f}");
    // (the identity itself, for every pair of 8-bit operands: N == V of a - b is a >= b, signed)
    for a in i8::MIN..=i8::MAX {
        for b in i8::MIN..=i8::MAX {
            let r = a.wrapping_sub(b);
            let (n, v) = (r < 0, (a ^ r) & (!b ^ r) < 0);
            assert_eq!(n == v, a >= b, "{a} - {b}");
        }
    }
}

#[test]
fn a_location_read_after_its_write_is_the_written_value() {
    let mut f = lowered(&[Some(ADD_X0_1), Some(ADD_X1_X0_1)]);
    assert_eq!(count(&f, |op| matches!(op, Op::Get(mir::Loc::X(0)))), 2);
    let n = forward(&mut f);
    f.verify().unwrap();
    assert_eq!(n, 1, "{f}");
    assert_eq!(count(&f, |op| matches!(op, Op::Get(mir::Loc::X(0)))), 1, "{f}");
}

#[test]
fn flags_written_again_before_any_read_are_dead() {
    let mut f = lowered(&[Some(ADDS_X0_X0_1), Some(ADDS_X0_X0_1)]);
    let st = simplify(&mut f);
    f.verify().unwrap();
    // (the first ADDS's four flags and its X0 are written again before anything reads them; the second's leave by
    // the return)
    assert_eq!(st.dead_writes, 5, "{f}");
    assert_eq!(count(&f, |op| matches!(op, Op::Set(mir::Loc::Flag(_), _))), 4, "{f}");
}

#[test]
fn a_call_reads_every_location() {
    let mut f = lowered(&[Some(ADDS_X0_X0_1), None, Some(ADDS_X0_X0_1)]);
    let st = simplify(&mut f);
    f.verify().unwrap();
    assert_eq!(st.dead_writes, 0, "{f}");
    assert_eq!(st.forwarded, 0, "{f}");
}

#[test]
fn a_write_read_in_another_block_lives() {
    // b0: adds x0, x0, #1; jump b1.  b1: x1 = x0 + 1; adds; return
    let mut f = Function::new(PC);
    let b0 = f.start;
    let b1 = f.add_block(PC + 4);
    sem::lower(&mut f, b0, PC, &a64::decode(ADDS_X0_X0_1).unwrap()).unwrap();
    f.terminate(b0, Term::Jump(mir::Edge::new(mir::Dest::Block(b1), false)));
    sem::lower(&mut f, b1, PC + 4, &a64::decode(ADD_X1_X0_1).unwrap()).unwrap();
    sem::lower(&mut f, b1, PC + 8, &a64::decode(ADDS_X0_X0_1).unwrap()).unwrap();
    f.terminate(b1, Term::Return);
    let st = simplify(&mut f);
    f.verify().unwrap();
    // (b0's X0 is read in b1; its flags are written again there before any read)
    assert_eq!(st.dead_writes, 4, "{f}");
    assert_eq!(count(&f, |op| matches!(op, Op::Set(mir::Loc::X(0), _))), 2, "{f}");
}

const FADD_S0_S1_S2: u32 = 0x1e22_2820; // fadd s0, s1, s2
const FMUL_S3_S0_S2: u32 = 0x1e22_0803; // fmul s3, s0, s2

#[test]
fn the_fpcr_and_register_reads_of_float_instructions_are_shared() {
    let mut f = lowered(&[Some(FADD_S0_S1_S2), Some(FMUL_S3_S0_S2)]);
    let checked =
        |f: &Function| f.block(f.start).insts.iter().filter(|&&v| matches!(f.inst(v).op, Op::Checked { .. })).count();
    let st = simplify(&mut f);
    f.verify().unwrap();
    assert!(st.shared > 0, "{st:?}");
    assert_eq!(checked(&f), 2, "{f}");
    // (one FPCR read for both instructions' helpers, and V2's lane read once: forwarded, then shared)
    let count =
        |f: &Function, want: fn(&Op) -> bool| f.block(f.start).insts.iter().filter(|&&v| want(&f.inst(v).op)).count();
    assert_eq!(count(&f, |op| matches!(op, Op::Get(mir::Loc::Fpcr))), 1, "{f}");
    assert_eq!(count(&f, |op| matches!(op, Op::Get(mir::Loc::V(2)))), 1, "{f}");
    assert_eq!(f.helpers().count(), 2, "{f}");
}

#[test]
fn a_float_instruction_does_not_end_a_run_of_marks() {
    let mut f = lowered(&[Some(STR_X1_X0), Some(FADD_S0_S1_S2), Some(STR_X2_X0_8)]);
    share_marks(&mut f);
    f.verify().unwrap();
    assert_eq!(marks(&f), [16], "{f}");
}

/// A chain of `n` blocks, each setting X0 and going to the next, the last one returning; the third goes back to the
/// first (a loop).
fn chain(n: u32) -> Function {
    let mut f = Function::new(0x8000_0000);
    let blocks: Vec<mir::BlockId> =
        (0..n).map(|i| if i == 0 { f.start } else { f.add_block(0x8000_0000 + 4 * u64::from(i)) }).collect();
    for (i, &b) in blocks.iter().enumerate() {
        let k = f.push(b, Op::Const { ty: mir::Type::I64, value: i as u128 });
        f.push(b, Op::Set(mir::Loc::X(0), k));
        let term = match blocks.get(i + 1) {
            Some(&next) if i == 2 => {
                let z = f.push(b, Op::Get(mir::Loc::Flag(mir::Flag::Z)));
                let back = mir::Edge::new(mir::Dest::Block(blocks[0]), true);
                Term::Branch { cond: z, then: back, otherwise: mir::Edge::new(mir::Dest::Block(next), false) }
            }
            Some(&next) => Term::Jump(mir::Edge::new(mir::Dest::Block(next), false)),
            None => Term::Return,
        };
        f.terminate(b, term);
    }
    f.verify().unwrap();
    f
}

#[test]
fn a_small_function_is_not_split() {
    let f = chain(8);
    assert_eq!(split(f.clone(), SplitOptions::default()), vec![f]);
}

#[test]
fn a_split_function_is_a_trampoline_and_pieces_that_go_to_each_other() {
    let f = chain(12);
    let pieces = split(f, SplitOptions { over: 1, piece: 9 });
    assert!(pieces.len() >= 3, "a trampoline and two pieces at least: {}", pieces.len());
    let t = &pieces[0];
    assert_eq!(t.name(), "f_80000000");
    assert!(t.wrapper && t.block_count() == 1);
    assert!(matches!(
        t.block(t.start).term,
        Some(Term::Jump(mir::Edge { to: mir::Dest::Piece { piece: 1, entry: 0 }, .. }))
    ));
    for (i, p) in pieces.iter().enumerate().skip(1) {
        p.verify().unwrap_or_else(|e| panic!("{e}\n{p}"));
        assert_eq!(p.name(), format!("f_80000000.p{i}"));
        assert!(!p.entries.is_empty(), "every piece is entered: {p}");
    }
    mir::verify_pieces(&pieces).unwrap();
    // (every block is in one piece, and the loop's back edge, a poll, keeps its poll across a cut)
    let blocks: usize = pieces[1..].iter().map(Function::block_count).sum();
    assert_eq!(blocks, 12);
    let polls = pieces[1..]
        .iter()
        .flat_map(|p| p.blocks().flat_map(|(_, b)| b.term.as_ref().unwrap().edges()))
        .filter(|e| e.poll)
        .count();
    assert_eq!(polls, 1);
}

#[test]
fn a_cut_goes_where_fewest_edges_cross_and_not_through_a_loop() {
    // (the loop over the first three blocks stays in one piece: its back edge weighs more than a cut elsewhere)
    let f = chain(12);
    let pieces = split(f, SplitOptions { over: 1, piece: 12 });
    let first = &pieces[1];
    let pcs: Vec<u64> = first.blocks().map(|(_, b)| b.pc).collect();
    assert!(pcs.contains(&0x8000_0000) && pcs.contains(&0x8000_0008), "{first}");
    assert!(cost(&chain(12)) > 12);
}

#[test]
fn stack_derived_register_stores_drop_their_marks() {
    let mut f = Function::new(PC);
    let b = f.start;
    let sp0 = f.push(b, Op::Get(Loc::Sp));
    let frame = f.push(b, Op::Const { ty: Type::I64, value: 64 });
    let sp1 = f.push(b, Op::Bin(BinOp::Sub, sp0, frame));
    f.push(b, Op::Set(Loc::Sp, sp1));
    let sp = f.push(b, Op::Get(Loc::Sp));
    let off = f.push(b, Op::Const { ty: Type::I64, value: 16 });
    let ptr = f.push(b, Op::Bin(BinOp::Add, sp, off));
    f.push(b, Op::Set(Loc::X(0), ptr));
    let x0 = f.push(b, Op::Get(Loc::X(0)));
    let val = f.push(b, Op::Get(Loc::X(1)));
    f.push(b, Op::Store { addr: x0, value: val, space: mir::Space::Guest, order: None });
    f.push(b, Op::Mark { addr: x0, bytes: 8 });
    f.terminate(b, Term::Return);
    f.verify().unwrap();
    share_marks(&mut f);
    f.verify().unwrap();
    assert!(marks(&f).is_empty(), "in-frame stack-derived store mark should be eliminated: {f}");
}

#[test]
fn stack_derived_store_outside_allocation_keeps_its_mark() {
    // 1. Store through SP + large offset outside a 64-byte stack frame keeps its mark.
    let mut f = Function::new(PC);
    let b = f.start;
    let sp0 = f.push(b, Op::Get(Loc::Sp));
    let frame = f.push(b, Op::Const { ty: Type::I64, value: 64 });
    let sp1 = f.push(b, Op::Bin(BinOp::Sub, sp0, frame));
    f.push(b, Op::Set(Loc::Sp, sp1));
    let sp = f.push(b, Op::Get(Loc::Sp));
    let val = f.push(b, Op::Get(Loc::X(1)));

    // Outside above frame: SP + 0x100000
    let big = f.push(b, Op::Const { ty: Type::I64, value: 0x10_0000 });
    let far = f.push(b, Op::Bin(BinOp::Add, sp, big));
    f.push(b, Op::Set(Loc::X(0), far));
    let x0 = f.push(b, Op::Get(Loc::X(0)));
    f.push(b, Op::Store { addr: x0, value: val, space: mir::Space::Guest, order: None });
    f.push(b, Op::Mark { addr: x0, bytes: 8 });

    // Partially crossing the end of the 64-byte frame: [SP + 60, SP + 68)
    let edge = f.push(b, Op::Const { ty: Type::I64, value: 60 });
    let partial = f.push(b, Op::Bin(BinOp::Add, sp, edge));
    f.push(b, Op::Set(Loc::X(2), partial));
    let x2 = f.push(b, Op::Get(Loc::X(2)));
    f.push(b, Op::Store { addr: x2, value: val, space: mir::Space::Guest, order: None });
    f.push(b, Op::Mark { addr: x2, bytes: 8 });

    // Below SP: SP - 8
    let neg = f.push(b, Op::Const { ty: Type::I64, value: 8 });
    let below = f.push(b, Op::Bin(BinOp::Sub, sp, neg));
    f.push(b, Op::Set(Loc::X(3), below));
    let x3 = f.push(b, Op::Get(Loc::X(3)));
    f.push(b, Op::Store { addr: x3, value: val, space: mir::Space::Guest, order: None });
    f.push(b, Op::Mark { addr: x3, bytes: 8 });

    f.terminate(b, Term::Return);
    f.verify().unwrap();
    share_marks(&mut f);
    f.verify().unwrap();
    assert_eq!(marks(&f), [8, 8, 8], "out-of-frame stack-derived marks must be preserved: {f}");

    // 2. Without an explicit stack allocation in the block, SP + 16 is not proven on the stack.
    let mut g = Function::new(PC);
    let gb = g.start;
    let gsp = g.push(gb, Op::Get(Loc::Sp));
    let goff = g.push(gb, Op::Const { ty: Type::I64, value: 16 });
    let gptr = g.push(gb, Op::Bin(BinOp::Add, gsp, goff));
    g.push(gb, Op::Set(Loc::X(0), gptr));
    let gx0 = g.push(gb, Op::Get(Loc::X(0)));
    let gval = g.push(gb, Op::Get(Loc::X(1)));
    g.push(gb, Op::Store { addr: gx0, value: gval, space: mir::Space::Guest, order: None });
    g.push(gb, Op::Mark { addr: gx0, bytes: 8 });
    g.terminate(gb, Term::Return);
    g.verify().unwrap();
    share_marks(&mut g);
    g.verify().unwrap();
    assert_eq!(marks(&g), [8], "unbounded SP-derived store without frame allocation must keep its mark: {g}");
}

#[test]
fn ordered_atomic_and_exclusive_stack_marks_are_preserved() {
    let mut f = Function::new(PC);
    let b = f.start;
    let sp0 = f.push(b, Op::Get(Loc::Sp));
    let frame = f.push(b, Op::Const { ty: Type::I64, value: 64 });
    let sp1 = f.push(b, Op::Bin(BinOp::Sub, sp0, frame));
    f.push(b, Op::Set(Loc::Sp, sp1));
    let sp = f.push(b, Op::Get(Loc::Sp));
    let val = f.push(b, Op::Get(Loc::X(1)));

    // Direct SP ordered store (STLR X1, [SP])
    f.push(b, Op::Store { addr: sp, value: val, space: mir::Space::Guest, order: Some(mir::Order::SeqCst) });
    f.push(b, Op::Mark { addr: sp, bytes: 8 });

    // Stack-derived register ordered store (X0 = SP + 16; STLR X1, [X0])
    let off16 = f.push(b, Op::Const { ty: Type::I64, value: 16 });
    let ptr16 = f.push(b, Op::Bin(BinOp::Add, sp, off16));
    f.push(b, Op::Set(Loc::X(0), ptr16));
    let x0 = f.push(b, Op::Get(Loc::X(0)));
    f.push(b, Op::Store { addr: x0, value: val, space: mir::Space::Guest, order: Some(mir::Order::SeqCst) });
    f.push(b, Op::Mark { addr: x0, bytes: 8 });

    // Stack-derived register atomic RMW (X2 = SP + 24)
    let off24 = f.push(b, Op::Const { ty: Type::I64, value: 24 });
    let ptr24 = f.push(b, Op::Bin(BinOp::Add, sp, off24));
    f.push(b, Op::Set(Loc::X(2), ptr24));
    let x2 = f.push(b, Op::Get(Loc::X(2)));
    f.push(b, Op::AtomicRmw { op: mir::Rmw::Add, addr: x2, value: val, order: mir::Order::SeqCst });
    f.push(b, Op::Mark { addr: x2, bytes: 8 });

    // Stack-derived register exclusive store followed by a mark (X3 = SP + 32)
    let off32 = f.push(b, Op::Const { ty: Type::I64, value: 32 });
    let ptr32 = f.push(b, Op::Bin(BinOp::Add, sp, off32));
    f.push(b, Op::Set(Loc::X(3), ptr32));
    let x3 = f.push(b, Op::Get(Loc::X(3)));
    f.push(b, Op::Stxr { addr: x3, bytes: 8, value: val });
    f.push(b, Op::Mark { addr: x3, bytes: 8 });

    f.terminate(b, Term::Return);
    f.verify().unwrap();
    share_marks(&mut f);
    f.verify().unwrap();
    assert_eq!(marks(&f), [8, 8, 8, 8], "ordered/atomic/exclusive stack marks must be preserved: {f}");
}

#[test]
fn self_loop_invariant_mark_is_hoisted_to_exit_block() {
    let mut f = Function::new(PC);
    let loop_b = f.start;
    let done_b = f.add_block(PC + 16);
    let x0 = f.push(loop_b, Op::Get(Loc::X(0)));
    let val = f.push(loop_b, Op::Get(Loc::X(1)));
    f.push(loop_b, Op::Store { addr: x0, value: val, space: mir::Space::Guest, order: None });
    f.push(loop_b, Op::Mark { addr: x0, bytes: 8 });
    let cond = f.push(loop_b, Op::Const { ty: Type::I1, value: 1 });
    f.terminate(
        loop_b,
        Term::Branch {
            cond,
            then: mir::Edge::new(mir::Dest::Block(loop_b), false),
            otherwise: mir::Edge::new(mir::Dest::Block(done_b), false),
        },
    );
    f.terminate(done_b, Term::Return);
    f.verify().unwrap();
    share_marks(&mut f);
    f.verify().unwrap();
    assert!(marks(&f).is_empty(), "unpolled loop body should have no invariant marks left: {f}");
    let total_marks: usize =
        f.blocks().flat_map(|(_, blk)| blk.insts.iter()).filter(|&&v| matches!(f.inst(v).op, Op::Mark { .. })).count();
    assert_eq!(total_marks, 1, "hoisted mark should appear once in exit trampoline: {f}");
}

#[test]
fn polled_self_loop_keeps_its_mark_in_loop_body() {
    let mut f = Function::new(PC);
    let loop_b = f.start;
    let done_b = f.add_block(PC + 16);
    let x0 = f.push(loop_b, Op::Get(Loc::X(0)));
    let val = f.push(loop_b, Op::Get(Loc::X(1)));
    f.push(loop_b, Op::Store { addr: x0, value: val, space: mir::Space::Guest, order: None });
    f.push(loop_b, Op::Mark { addr: x0, bytes: 8 });
    let cond = f.push(loop_b, Op::Const { ty: Type::I1, value: 1 });
    f.terminate(
        loop_b,
        Term::Branch {
            cond,
            then: mir::Edge::new(mir::Dest::Block(loop_b), true),
            otherwise: mir::Edge::new(mir::Dest::Block(done_b), false),
        },
    );
    f.terminate(done_b, Term::Return);
    f.verify().unwrap();
    share_marks(&mut f);
    f.verify().unwrap();
    assert_eq!(marks(&f), [8], "polled loop must keep its mark before the back-edge poll: {f}");
    assert_eq!(f.block_count(), 2, "polled loop should not create an exit trampoline: {f}");
}

#[test]
fn the_passes_keep_every_ordered_access_and_barrier_in_order() {
    // (#1507: what an ordered access lowers to (sem's each_memory_ordering_class_lowers_with_its_ordering) must reach
    // the writer: the passes the lift runs (share_marks, then simplify) drop a dead plain load, as the control below
    // shows, but never an ordered one, even one whose value goes nowhere (into XZR) or at SP, nor an atomic, an
    // exclusive or a barrier, nor weaken or reorder one)
    // (an ordered access, atomic, exclusive or barrier, as text; empty for any other op)
    fn ordered_one(op: &Op) -> String {
        match op {
            Op::Load { ty, order: Some(o), .. } => format!("load {ty:?} {o:?}"),
            Op::Store { order: Some(o), .. } => format!("store {o:?}"),
            Op::AtomicRmw { op, order, .. } => format!("rmw {op:?} {order:?}"),
            Op::CmpXchg { .. } => "cmpxchg".to_string(),
            Op::Fence => "fence".to_string(),
            Op::Ldxr { bytes, .. } => format!("ldxr {bytes}"),
            Op::Stxr { bytes, .. } => format!("stxr {bytes}"),
            Op::Ldxp { bytes, .. } => format!("ldxp {bytes}"),
            Op::Stxp { bytes, .. } => format!("stxp {bytes}"),
            _ => String::new(),
        }
    }
    fn ordered(f: &Function) -> Vec<String> {
        f.blocks()
            .flat_map(|(_, b)| b.insts.iter().map(|&v| ordered_one(&f.inst(v).op)))
            .filter(|s| !s.is_empty())
            .collect()
    }
    let words = [
        (0xc8df_fc3f, "ldar xzr, [x1]"),
        (0x88df_fc3f, "ldar wzr, [x1]"),
        (0x08df_7c3f, "ldlarb wzr, [x1]"),
        (0xc8df_ffe0, "ldar x0, [sp]"),
        (0xf8bf_c03f, "ldapr xzr, [x1]"),
        (0xc89f_fc3f, "stlr xzr, [x1]"),
        (0xc89f_ffe0, "stlr x0, [sp]"),
        (0xf8e2_003f, "ldaddal x2, xzr, [x1]"),
        (0xb822_103f, "ldclr w2, wzr, [x1]"),
        (0xf8e2_803f, "swpal x2, xzr, [x1]"),
        (0xc8e2_fc3f, "casal x2, xzr, [x1]"),
        (0xc8ff_fc23, "casal xzr, x3, [x1]"),
        (0xc85f_fc3f, "ldaxr xzr, [x1]"),
        (0xc85f_7c3f, "ldxr xzr, [x1]"),
        (0xc803_fc3f, "stlxr w3, xzr, [x1]"),
        (0xc81f_fc22, "stlxr wzr, x2, [x1]"),
        (0xc823_1424, "stxp w3, x4, x5, [x1]"),
        (0xc83f_1424, "stxp wzr, x4, x5, [x1]"),
        (0xc87f_883f, "ldaxp xzr, x2, [x1]"),
        (0xd503_39bf, "dmb ishld"),
        (0xd503_3bbf, "dmb ish"),
        (0xd503_3f9f, "dsb sy"),
        (0xd503_3fdf, "isb sy"),
    ];
    for (w, name) in words {
        assert_eq!(a64::decode(w).expect("a word that decodes").to_string(), name);
    }
    // each on its own, and all in one function (their order kept)
    let all: Vec<Option<u32>> = words.iter().map(|&(w, _)| Some(w)).collect();
    for (name, words) in words.iter().map(|&(w, name)| (name, vec![Some(w)])).chain([("all", all)]) {
        let mut f = lowered(&words);
        let before = ordered(&f);
        assert!(!before.is_empty(), "{name}");
        share_marks(&mut f);
        simplify(&mut f);
        f.verify().unwrap();
        assert_eq!(ordered(&f), before, "{name}:\n{f}");
    }
    // an ordered access kept when its result is overwritten after it (dead as a value, not as an access)
    for (words, name) in [
        ([0xc87f_883f, 0xd280_0002], "ldaxp xzr, x2, [x1]; mov x2, #0"),
        ([0xc85f_fc22, 0xd280_0002], "ldaxr x2, [x1]; mov x2, #0"),
        ([0xc8df_fc22, 0xd280_0002], "ldar x2, [x1]; mov x2, #0"),
        ([0xf8e2_0023, 0xd280_0003], "ldaddal x2, x3, [x1]; mov x3, #0"),
        ([0xf8ff_0023, 0xd280_0003], "ldaddal xzr, x3, [x1]; mov x3, #0"),
    ] {
        let printed: Vec<String> = words.iter().map(|w| a64::decode(*w).expect("a word").to_string()).collect();
        assert_eq!(printed.join("; "), name);
        let mut f = lowered(&words.map(Some));
        let before = ordered(&f);
        share_marks(&mut f);
        simplify(&mut f);
        f.verify().unwrap();
        assert_eq!(ordered(&f), before, "{name}:\n{f}");
    }
    // a plain store's mark before the next barrier or ordered access (the pass shares marks only up to one)
    let words = [
        0xf900_0001,
        0xf900_1004,
        0xd503_3fbf,
        0xf900_0402,
        0xc89f_fc23,
        0xf900_0805,
        0xc8df_fc26,
        0xf900_0c07,
        0xf8bf_c026,
        0xf900_1408,
        0xc85f_fc22,
        0xf900_1809,
        0xf8e2_003f,
        0xf900_1c0a,
        0xc8e2_fc23,
        0xf900_200b,
        0xc823_9424,
        0xf900_240c,
        0xc803_fc22,
        0xf900_280d,
        0xc87f_9424,
        0xf900_2c0e,
    ];
    let names = [
        "str x1, [x0, #0]",
        "str x4, [x0, #32]",
        "dmb sy",
        "str x2, [x0, #8]",
        "stlr x3, [x1]",
        "str x5, [x0, #16]",
        "ldar x6, [x1]",
        "str x7, [x0, #24]",
        "ldapr x6, [x1]",
        "str x8, [x0, #40]",
        "ldaxr x2, [x1]",
        "str x9, [x0, #48]",
        "ldaddal x2, xzr, [x1]",
        "str x10, [x0, #56]",
        "casal x2, x3, [x1]",
        "str x11, [x0, #64]",
        "stlxp w3, x4, x5, [x1]",
        "str x12, [x0, #72]",
        "stlxr w3, x2, [x1]",
        "str x13, [x0, #80]",
        "ldaxp x4, x5, [x1]",
        "str x14, [x0, #88]",
    ];
    for (w, name) in words.iter().zip(names) {
        assert_eq!(a64::decode(*w).expect("a word that decodes").to_string(), name);
    }
    let mut f = lowered(&words.map(Some));
    share_marks(&mut f);
    simplify(&mut f);
    f.verify().unwrap();
    let mut unmarked = 0;
    for &v in &f.block(f.start).insts {
        match f.inst(v).op {
            Op::Store { order: None, .. } => unmarked += 1,
            Op::Mark { .. } => unmarked = 0,
            ref op if !ordered_one(op).is_empty() => assert_eq!(unmarked, 0, "a mark past {op:?}:\n{f}"),
            _ => {}
        }
    }
    // (the first two stores' shared one, then each plain store's own, as a barrier or an ordered access parts each from
    // the next, and STLR's)
    assert_eq!(marks(&f).len(), 14, "{f}");
    // (and two stores, whose marks the pass shares, before each of those barriers and ordered accesses: the shared mark
    // before it, whichever it is)
    for &w in words[2..].iter().step_by(2) {
        let mut f = lowered(&[Some(0xf900_0001), Some(0xf900_1004), Some(w)]);
        share_marks(&mut f);
        simplify(&mut f);
        f.verify().unwrap();
        let (mut unmarked, mut barriers) = (0, 0);
        for &v in &f.block(f.start).insts {
            match f.inst(v).op {
                Op::Store { order: None, .. } => unmarked += 1,
                Op::Mark { .. } => unmarked = 0,
                ref op if !ordered_one(op).is_empty() => {
                    assert_eq!(unmarked, 0, "two stores' mark past {op:?}:\n{f}");
                    barriers += 1
                }
                _ => {}
            }
        }
        assert!(barriers > 0, "{f}");
    }
    // and in a single-block loop, whose invariant marks the pass may move to its exit: not past a barrier in the loop,
    // whichever ordered op it is
    for barrier in 0..10 {
        let mut f = Function::new(PC);
        let (b, l, exit) = (f.start, f.add_block(PC + 4), f.add_block(PC + 8));
        f.terminate(b, Term::Jump(Edge::new(Dest::Block(l), false)));
        let at = f.push(l, Op::Get(Loc::X(0)));
        let v = f.push(l, Op::Get(Loc::X(1)));
        f.push(l, Op::Store { addr: at, value: v, space: Space::Guest, order: None });
        f.push(l, Op::Mark { addr: at, bytes: 8 });
        let flag = f.push(l, Op::Get(Loc::X(2)));
        let (seq, i64) = (mir::Order::SeqCst, Type::I64);
        let (op, writes) = match barrier {
            0 => (Op::Fence, false),
            1 => (Op::Store { addr: flag, value: v, space: Space::Guest, order: Some(seq) }, true),
            2 => (Op::Load { ty: i64, addr: flag, order: Some(seq) }, false),
            3 => (Op::AtomicRmw { op: mir::Rmw::Add, addr: flag, value: v, order: seq }, true),
            4 => (Op::CmpXchg { addr: flag, expected: v, new: v }, true),
            5 => (Op::Ldxr { addr: flag, bytes: 8 }, false),
            6 => (Op::Stxr { addr: flag, bytes: 8, value: v }, true),
            7 => (Op::Ldxp { addr: flag, bytes: 8 }, false),
            8 => (Op::Load { ty: i64, addr: flag, order: Some(mir::Order::Acquire) }, false),
            _ => (Op::Stxp { addr: flag, bytes: 8, lo: v, hi: v }, true),
        };
        f.push(l, op);
        if writes {
            f.push(l, Op::Mark { addr: flag, bytes: 8 });
        }
        let c = f.push(l, Op::Const { ty: Type::I1, value: 1 });
        let (back, out) = (Edge::new(Dest::Block(l), false), Edge::new(Dest::Block(exit), false));
        f.terminate(l, Term::Branch { cond: c, then: back, otherwise: out });
        f.terminate(exit, Term::Return);
        f.verify().unwrap();
        share_marks(&mut f);
        simplify(&mut f);
        f.verify().unwrap();
        let (mut unmarked, mut barriers) = (0, 0);
        for &v in &f.block(l).insts {
            match f.inst(v).op {
                Op::Store { order: None, .. } => unmarked += 1,
                Op::Mark { .. } => unmarked = 0,
                ref op if !ordered_one(op).is_empty() => {
                    assert_eq!(unmarked, 0, "the loop's mark past its {op:?}:\n{f}");
                    barriers += 1
                }
                _ => {}
            }
        }
        assert_eq!(barriers, 1, "{f}");
    }
    // (the control, alone: a plain load into XZR is dead, and simplify drops it)
    let mut f = lowered(&[Some(0xf940_003f)]);
    let plain = |f: &Function| f.block(f.start).insts.iter().any(|&v| matches!(f.inst(v).op, Op::Load { .. }));
    assert!(plain(&f), "ldr xzr, [x1] lowers to a load\n{f}");
    simplify(&mut f);
    assert!(!plain(&f), "the passes drop a dead plain load\n{f}");
}
