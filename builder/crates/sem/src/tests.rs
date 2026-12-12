//! Structural checks: every instruction the decoder accepts lowers to IR the verifier accepts, or says why not. What
//! the IR computes is checked against Unicorn (tests/py/test_lifter_semantics.py).

use super::*;
use mir::{Function, Term};

fn xorshift(state: &mut u64) -> u32 {
    *state ^= *state >> 12;
    *state ^= *state << 25;
    *state ^= *state >> 27;
    (state.wrapping_mul(0x2545_f491_4f6c_dd1d) >> 32) as u32
}

#[test]
fn every_decoded_word_lowers_to_valid_ir() {
    let mut state = 0x1234_5678_9abc_def1u64;
    let (mut lowered, mut unsupported, mut undefined) = (0, 0, 0);
    for _ in 0..400_000 {
        let w = xorshift(&mut state);
        let Some(insn) = a64::decode(w) else { continue };
        let mut f = Function::new(0x8000_0000);
        let b = f.start;
        match lower(&mut f, b, 0x8000_0000, &insn) {
            Ok(()) => {
                lowered += 1;
                f.terminate(b, Term::Return);
                if let Err(e) = f.verify() {
                    panic!("{w:#010x} ({insn}): {e}\n{f}");
                }
            }
            Err(Fault::Unsupported(_)) => unsupported += 1,
            Err(Fault::Undefined) => undefined += 1,
        }
    }
    assert!(lowered > 50_000, "{lowered} lowered, {unsupported} unsupported, {undefined} undefined");
}

/// The same over the floating-point and Advanced SIMD groups (words with their group bits set).
#[test]
fn every_simd_word_lowers_to_valid_ir() {
    let mut state = 0x0bad_5eed_1234_5678u64;
    let groups: [(u32, u32); 6] = [
        (0x1e00_0000, 0x0e00_0000),
        (0x5f00_0000, 0x1e00_0000),
        (0x5f00_0000, 0x1f00_0000),
        (0xbf00_0000, 0x0c00_0000),
        (0xbf00_0000, 0x0d00_0000),
        (0x3a00_0000, 0x2c00_0000),
    ];
    // (the words drawn first, in the same order; then checked on a thread per part, each word as before)
    let mut words = Vec::with_capacity(groups.len() * 100_000);
    for &(mask, value) in &groups {
        for _ in 0..100_000 {
            words.push((xorshift(&mut state) & !mask) | value);
        }
    }
    let threads = std::thread::available_parallelism().map_or(4, std::num::NonZero::get);
    let parts: Vec<Result<(usize, NanMidStats), String>> = std::thread::scope(|scope| {
        let handles: Vec<_> = words
            .chunks(words.len().div_ceil(threads))
            .map(|part| {
                scope.spawn(move || {
                    let (mut lowered, mut mid) = (0, NanMidStats::default());
                    for &w in part {
                        let Some(insn) = a64::decode(w) else { continue };
                        let mut f = Function::new(0x8000_0000);
                        let b = f.start;
                        if lower(&mut f, b, 0x8000_0000, &insn).is_ok() {
                            lowered += 1;
                            f.terminate(b, Term::Return);
                            if let Err(e) = f.verify() {
                                return Err(format!("{w:#010x} ({insn}): {e}\n{f}"));
                            }
                            // (and with the float slow paths' middle path: its helpers verify too)
                            mid += nan_mid(&mut f);
                            if let Err(e) = f.verify() {
                                return Err(format!("{w:#010x} ({insn}) with the middle path: {e}\n{f}"));
                            }
                        }
                    }
                    Ok((lowered, mid))
                })
            })
            .collect();
        handles.into_iter().map(|h| h.join().expect("a part's thread")).collect()
    });
    let (mut lowered, mut mid) = (0, NanMidStats::default());
    for part in parts {
        let (l, m) = part.unwrap_or_else(|e| panic!("{e}"));
        lowered += l;
        mid += m;
    }
    assert!(lowered > 100_000, "{lowered} lowered");
    assert!(mid.mid > 1000 && mid.mid < mid.checks, "{mid:?}");
}

#[test]
fn add_immediate_reads_and_writes_the_right_registers() {
    // add x0, sp, #16
    let insn = a64::decode(0x910043e0).unwrap();
    let mut f = Function::new(0x8000_0000);
    let b = f.start;
    lower(&mut f, b, 0x8000_0000, &insn).unwrap();
    f.terminate(b, Term::Return);
    let text = f.to_string();
    assert!(text.contains("get sp") && text.contains("set x0"), "{text}");
}

/// `w` (which reads `what`) lowered into a function of its own, verified: its text, or the fault.
fn lowered(w: u32, what: &str) -> Result<String, Fault> {
    function(w, what).map(|f| f.to_string())
}

/// `w` (which reads `what`) lowered into a function of its own, verified, or the fault.
fn function(w: u32, what: &str) -> Result<Function, Fault> {
    let insn = a64::decode(w).expect("a word that decodes");
    assert_eq!(insn.to_string(), what);
    let mut f = Function::new(0x8000_0000);
    let b = f.start;
    lower(&mut f, b, 0x8000_0000, &insn)?;
    f.terminate(b, Term::Return);
    f.verify().unwrap();
    Ok(f)
}

/// What an ordered access or a barrier lowers to (its address computed from the base register, x1 or SP).
#[derive(Clone, Copy, Debug)]
enum Lowers {
    /// One load of the type with the ordering, into x0.
    Load(mir::Type, mir::Order),
    /// One load of the type with the ordering, into XZR (its value goes nowhere, its ordering still holds).
    LoadZr(mir::Type, mir::Order),
    /// One store of x0's low bytes with the ordering, then its bytes marked.
    Store(mir::Type, mir::Order),
    /// The same, of XZR (zero).
    StoreZr(mir::Type, mir::Order),
    /// One sequentially consistent RMW of x2's low bytes, the old value into x0, then its bytes marked.
    Rmw(mir::Rmw, mir::Type),
    /// The same, the old value into XZR (STADD and the like).
    RmwZr(mir::Rmw, mir::Type),
    /// The same of XZR (zero), the old value into x0 (its write and ordering still made).
    RmwOfZr(mir::Rmw, mir::Type),
    /// The same of XZR into XZR (STADD XZR and the like).
    RmwOfZrZr(mir::Rmw, mir::Type),
    /// One compare-exchange of the type (x2 for x0, or the pair x2, x3 for x4, x5), the old value into x2 (and x3),
    /// then its bytes marked.
    Cas(mir::Type, bool),
    /// A compare-exchange of XZR (zero) for x0, the old value into XZR (its access still made).
    CasZr(mir::Type),
    /// A compare-exchange of x1 for x0 at [x1], the old value into x1: its mark at the address it accessed, not at
    /// x1 read again after it.
    CasBase(mir::Type),
    /// The monitor's load of so many bytes, into x0.
    Ldxr(u32),
    /// The same, into XZR.
    LdxrZr(u32),
    /// The monitor's store of x0, so many bytes, its status into w3.
    Stxr(u32),
    /// The same, its status into WZR (its store still made).
    StxrZr(u32),
    /// The monitor's load of a pair of so many bytes each, into x0 and x2.
    Ldxp(u32),
    /// The same, into XZR and x2 (both halves still read).
    LdxpZr(u32),
    /// The same, into x0 and XZR (both halves still read).
    LdxpZr2(u32),
    /// The monitor's store of the pair x0, x2, so many bytes each, its status into w3.
    Stxp(u32),
    /// The same, its status into WZR.
    StxpZr(u32),
    /// One full fence.
    Fence,
}

/// The guest memory accesses and barriers `f` makes, in order: its ops but those that only make a value, or read or
/// write a register.
fn effects(f: &Function) -> Vec<(mir::Value, Op)> {
    let mut out = Vec::new();
    for (_, b) in f.blocks() {
        for &v in &b.insts {
            let op = &f.inst(v).op;
            if !op.is_pure() && !matches!(op, Op::Get(_) | Op::Set(..)) {
                out.push((v, op.clone()));
            }
        }
    }
    out
}

/// Whether `v` is `of` or is computed from it.
fn computed_from(f: &Function, v: mir::Value, of: mir::Value) -> bool {
    v == of || f.inst(v).op.operands().into_iter().any(|o| computed_from(f, o, of))
}

/// Whether `v` is computed from location `l`'s value on entry.
fn from_loc(f: &Function, v: mir::Value, l: mir::Loc) -> bool {
    f.inst(v).op == Op::Get(l) || f.inst(v).op.operands().into_iter().any(|o| from_loc(f, o, l))
}

/// Whether `v` is computed from guest register `n`'s value on entry.
fn from_x(f: &Function, v: mir::Value, n: u8) -> bool {
    from_loc(f, v, mir::Loc::X(n))
}

/// Whether `f` leaves in guest register `n` a value computed from `of`.
fn sets_x(f: &Function, n: u8, of: mir::Value) -> bool {
    let mut last = None;
    for (_, b) in f.blocks() {
        for &v in &b.insts {
            if let Op::Set(mir::Loc::X(m), s) = f.inst(v).op
                && m == n
            {
                last = Some(s);
            }
        }
    }
    last.is_some_and(|s| computed_from(f, s, of))
}

/// Whether `f` lowers to what `wants` says, its address from `base`, in one block (so that every op of it runs), and to
/// no other access or barrier.
fn lowers_as(f: &Function, wants: Lowers, base: mir::Loc) -> bool {
    use mir::Space;
    if f.block_count() != 1 {
        return false;
    }
    // (the address: the base register itself, as these forms have no offset; or it plus zero)
    let x1 = |a: mir::Value| match f.inst(a).op {
        Op::Get(l) => l == base,
        Op::Bin(mir::BinOp::Add, x, k) => {
            f.inst(x).op == Op::Get(base) && matches!(f.inst(k).op, Op::Const { value: 0, .. })
        }
        _ => false,
    };
    // (a mark's address: the access's, or the base register read again before anything writes it)
    let insts = &f.block(f.start).insts;
    let written = insts.iter().position(|&v| matches!(f.inst(v).op, Op::Set(l, _) if l == base)).unwrap_or(insts.len());
    let same = |a: mir::Value, at: mir::Value| {
        a == at || (x1(a) && insts.iter().position(|&v| v == a).is_some_and(|i| i < written))
    };
    let marks = |m: &Op, ty: mir::Type, at: mir::Value| matches!(*m, Op::Mark { addr, bytes } if same(addr, at) && bytes == ty.bits() / 8);
    match (wants, &effects(f)[..]) {
        (Lowers::Load(ty, order) | Lowers::LoadZr(ty, order), [(v, Op::Load { ty: t, addr, order: o })]) => {
            *t == ty && *o == Some(order) && x1(*addr) && (matches!(wants, Lowers::LoadZr(..)) || sets_x(f, 0, *v))
        }
        (
            Lowers::Store(ty, order) | Lowers::StoreZr(ty, order),
            [(_, Op::Store { addr, value, space: Space::Guest, order: o }), (_, m)],
        ) => {
            let zr = matches!(wants, Lowers::StoreZr(..));
            *o == Some(order)
                && x1(*addr)
                && f.ty(*value) == Some(ty)
                && (zr || from_x(f, *value, 0))
                && marks(m, ty, *addr)
        }
        (
            Lowers::Rmw(rmw, ty) | Lowers::RmwZr(rmw, ty) | Lowers::RmwOfZr(rmw, ty) | Lowers::RmwOfZrZr(rmw, ty),
            [(v, Op::AtomicRmw { op, addr, value, order }), (_, m)],
        ) => {
            *op == rmw
                && *order == mir::Order::SeqCst
                && x1(*addr)
                && f.ty(*value) == Some(ty)
                && (matches!(wants, Lowers::RmwOfZr(..) | Lowers::RmwOfZrZr(..)) || from_x(f, *value, 2))
                && (matches!(wants, Lowers::RmwZr(..) | Lowers::RmwOfZrZr(..)) || sets_x(f, 0, *v))
                && marks(m, ty, *addr)
        }
        (Lowers::Cas(ty, pair), [(v, Op::CmpXchg { addr, expected, new }), (_, m)]) => {
            let (from, to) = if pair { ([2, 3], [4, 5]) } else { ([2, 2], [0, 0]) };
            x1(*addr)
                && f.ty(*expected) == Some(ty)
                && from.iter().all(|&n| from_x(f, *expected, n))
                && to.iter().all(|&n| from_x(f, *new, n))
                && sets_x(f, 2, *v)
                && (!pair || sets_x(f, 3, *v))
                && marks(m, ty, *addr)
        }
        (Lowers::CasBase(ty), [(v, Op::CmpXchg { addr, expected, new }), (_, Op::Mark { addr: at, bytes })]) => {
            x1(*addr)
                && f.ty(*expected) == Some(ty)
                && from_x(f, *expected, 1)
                && from_x(f, *new, 0)
                && sets_x(f, 1, *v)
                && same(*at, *addr)
                && *bytes == ty.bits() / 8
        }
        (Lowers::CasZr(ty), [(_, Op::CmpXchg { addr, expected, new }), (_, m)]) => {
            x1(*addr) && f.ty(*expected) == Some(ty) && from_x(f, *new, 0) && marks(m, ty, *addr)
        }
        (Lowers::Ldxr(n) | Lowers::LdxrZr(n), [(v, Op::Ldxr { addr, bytes })]) => {
            *bytes == n && x1(*addr) && (matches!(wants, Lowers::LdxrZr(_)) || sets_x(f, 0, *v))
        }
        (Lowers::Stxr(n) | Lowers::StxrZr(n), [(v, Op::Stxr { addr, bytes, value })]) => {
            *bytes == n && x1(*addr) && from_x(f, *value, 0) && (matches!(wants, Lowers::StxrZr(_)) || sets_x(f, 3, *v))
        }
        (Lowers::Ldxp(n) | Lowers::LdxpZr(n) | Lowers::LdxpZr2(n), [(v, Op::Ldxp { addr, bytes })]) => {
            *bytes == n
                && x1(*addr)
                && (matches!(wants, Lowers::LdxpZr(_)) || sets_x(f, 0, *v))
                && (matches!(wants, Lowers::LdxpZr2(_)) || sets_x(f, 2, *v))
        }
        (Lowers::Stxp(n) | Lowers::StxpZr(n), [(v, Op::Stxp { addr, bytes, lo, hi })]) => {
            let zr = matches!(wants, Lowers::StxpZr(_));
            *bytes == n && x1(*addr) && from_x(f, *lo, 0) && from_x(f, *hi, 2) && (zr || sets_x(f, 3, *v))
        }
        (Lowers::Fence, [(_, Op::Fence)]) => true,
        _ => false,
    }
}

#[test]
fn each_memory_ordering_class_lowers_with_its_ordering() {
    // (#1507: the ordering the lifter gives every class of ordered access, pinned, so that a change to the lifter cannot
    // weaken one unseen: LDAR, LDLAR, STLR and STLLR sequentially consistent, LDAPR an acquire load, the LSE atomics
    // sequentially consistent and CAS and CASP compare-exchanges (seq_cst in the writer) whatever their A and L bits,
    // the exclusives the runtime's monitor (whose ordering lift::whole's tests pin), every barrier one full fence. Every
    // size and every A and L bit of each, into a register and into XZR, at x1 and at SP: the access is the function's
    // only memory op, in its one
    // block, its address the base register, its value computed from the instruction's registers and its result written
    // to them (what they
    // compute is tests/py/test_lifter_semantics.py's, against Unicorn, but for the exclusives', which it leaves out), a
    // store's or RMW's mark after it with its size. Each word is named: the decoder must agree, so a mistyped word does
    // not pass as another instruction. The writer's spelling of each is pinned in
    // llvm::tests::each_ordered_op_is_written_with_its_ordering)
    use Lowers::*;
    use mir::{Order::*, Rmw, Type};
    let mut rows: Vec<(u32, String, Lowers)> = Vec::new();
    for size in 0..4u32 {
        let t = [Type::I8, Type::I16, Type::I32, Type::I64][size as usize];
        let (r, s, at) = (if size == 3 { "x" } else { "w" }, ["b", "h", "", ""][size as usize], size << 30);
        let zr = if size == 3 { "xzr" } else { "wzr" };
        rows.push((at | 0x08df_fc20, format!("ldar{s} {r}0, [x1]"), Load(t, SeqCst)));
        rows.push((at | 0x08df_7c20, format!("ldlar{s} {r}0, [x1]"), Load(t, SeqCst)));
        rows.push((at | 0x089f_fc20, format!("stlr{s} {r}0, [x1]"), Store(t, SeqCst)));
        rows.push((at | 0x089f_7c20, format!("stllr{s} {r}0, [x1]"), Store(t, SeqCst)));
        rows.push((at | 0x089f_fc3f, format!("stlr{s} {zr}, [x1]"), StoreZr(t, SeqCst)));
        rows.push((at | 0x089f_7c3f, format!("stllr{s} {zr}, [x1]"), StoreZr(t, SeqCst)));
        rows.push((at | 0x38bf_c020, format!("ldapr{s} {r}0, [x1]"), Load(t, Acquire)));
        rows.push((at | 0x08df_fc3f, format!("ldar{s} {zr}, [x1]"), LoadZr(t, SeqCst)));
        rows.push((at | 0x08df_7c3f, format!("ldlar{s} {zr}, [x1]"), LoadZr(t, SeqCst)));
        rows.push((at | 0x38bf_c03f, format!("ldapr{s} {zr}, [x1]"), LoadZr(t, Acquire)));
        for (o0, la, sl) in [(0, "", ""), (1, "a", "l")] {
            rows.push((at | 0x085f_7c20 | o0 << 15, format!("ld{la}xr{s} {r}0, [x1]"), Ldxr(1 << size)));
            rows.push((at | 0x085f_7c3f | o0 << 15, format!("ld{la}xr{s} {zr}, [x1]"), LdxrZr(1 << size)));
            rows.push((at | 0x0803_7c20 | o0 << 15, format!("st{sl}xr{s} w3, {r}0, [x1]"), Stxr(1 << size)));
            rows.push((at | 0x081f_7c20 | o0 << 15, format!("st{sl}xr{s} wzr, {r}0, [x1]"), StxrZr(1 << size)));
        }
        // (the A and L bits: neither, A, L, both)
        for (i, o) in ["", "a", "l", "al"].into_iter().enumerate() {
            let (a, l) = (i as u32 & 1, i as u32 >> 1);
            for (o3, opc, name, rmw) in [
                (0, 0, "ldadd", Rmw::Add),
                (0, 1, "ldclr", Rmw::And),
                (0, 2, "ldeor", Rmw::Xor),
                (0, 3, "ldset", Rmw::Or),
                (0, 4, "ldsmax", Rmw::Max),
                (0, 5, "ldsmin", Rmw::Min),
                (0, 6, "ldumax", Rmw::UMax),
                (0, 7, "ldumin", Rmw::UMin),
                (1, 0, "swp", Rmw::Xchg),
            ] {
                let w = at | 0x3822_0020 | a << 23 | l << 22 | o3 << 15 | opc << 12;
                rows.push((w, format!("{name}{o}{s} {r}2, {r}0, [x1]"), Rmw(rmw, t)));
                // (into XZR: STADD and the like, which the decoder prints as their LD forms)
                rows.push((w | 31, format!("{name}{o}{s} {r}2, {zr}, [x1]"), RmwZr(rmw, t)));
                rows.push((w | 0x1d << 16, format!("{name}{o}{s} {zr}, {r}0, [x1]"), RmwOfZr(rmw, t)));
                rows.push((w | 0x1d << 16 | 31, format!("{name}{o}{s} {zr}, {zr}, [x1]"), RmwOfZrZr(rmw, t)));
            }
            rows.push((at | 0x08a2_7c20 | a << 22 | l << 15, format!("cas{o}{s} {r}2, {r}0, [x1]"), Cas(t, false)));
            rows.push((at | 0x08bf_7c20 | a << 22 | l << 15, format!("cas{o}{s} {zr}, {r}0, [x1]"), CasZr(t)));
            rows.push((at | 0x08a1_7c20 | a << 22 | l << 15, format!("cas{o}{s} {r}1, {r}0, [x1]"), CasBase(t)));
            if size >= 2 {
                // (the pairs: of words and of doublewords)
                let (sz, pair) = (size - 2, if size == 3 { Type::I128 } else { Type::I64 });
                let w = 0x0822_7c24 | sz << 30 | a << 22 | l << 15;
                rows.push((w, format!("casp{o} {r}2, {r}3, {r}4, {r}5, [x1]"), Cas(pair, true)));
            }
        }
        if size >= 2 {
            let sz = size - 2;
            for (o0, la, sl) in [(0, "", ""), (1, "a", "l")] {
                rows.push((0x887f_0820 | sz << 30 | o0 << 15, format!("ld{la}xp {r}0, {r}2, [x1]"), Ldxp(4 << sz)));
                rows.push((0x887f_083f | sz << 30 | o0 << 15, format!("ld{la}xp {zr}, {r}2, [x1]"), LdxpZr(4 << sz)));
                rows.push((0x887f_7c20 | sz << 30 | o0 << 15, format!("ld{la}xp {r}0, {zr}, [x1]"), LdxpZr2(4 << sz)));
                let w = 0x8823_0820 | sz << 30 | o0 << 15;
                rows.push((w, format!("st{sl}xp w3, {r}0, {r}2, [x1]"), Stxp(4 << sz)));
                rows.push((w | 0x1c << 16, format!("st{sl}xp wzr, {r}0, {r}2, [x1]"), StxpZr(4 << sz)));
            }
        }
    }
    assert_eq!(rows.len(), 724);
    for (word, name, wants) in rows {
        // (each at x1 and at SP)
        for (rn, base, at) in [(1, mir::Loc::X(1), "[x1]"), (31, mir::Loc::Sp, "[sp]")] {
            let (word, name) = (word & !(0x1f << 5) | rn << 5, name.replace("[x1]", at));
            let f = function(word, &name).unwrap();
            assert!(lowers_as(&f, wants, base), "{name}: wants {wants:?}, lowers to {:?}\n{f}", effects(&f));
        }
    }
    // every CRm of DMB, DSB (SSBB and PSSBB among them) and ISB: one full fence, and no other access
    for base in [0xd503_30bf_u32, 0xd503_309f, 0xd503_30df] {
        for crm in 0..16 {
            let word = base | crm << 8;
            let insn = a64::decode(word).expect("a barrier decodes");
            assert!(matches!(insn, a64::Insn::Barrier { .. }), "{word:#010x}: {insn}");
            let f = function(word, &insn.to_string()).unwrap();
            assert!(lowers_as(&f, Fence, mir::Loc::X(1)), "{insn}: lowers to {:?}\n{f}", effects(&f));
        }
    }
}

#[test]
fn fp16_arithmetic_is_computed_in_single_precision() {
    for (w, what) in [
        (0x1ee2_2820, "fadd h0, h1, h2"),
        (0x1ee2_1820, "fdiv h0, h1, h2"),
        (0x1ee1_c020, "fsqrt h0, h1"),
        (0x4e42_1420, "fadd v0.8h, v1.8h, v2.8h"),
        (0x6e42_1c20, "fmul v0.8h, v1.8h, v2.8h"),
        (0x4e30_f820, "fmaxv h0, v1.8h"),
    ] {
        let text = lowered(w, what).unwrap_or_else(|e| panic!("{what}: {e:?}"));
        assert!(text.contains("fext") && text.contains("ftrunc"), "{what}: no half through single\n{text}");
    }
    // (the fused, estimate and fixed-point forms of halves stay uncovered: the guest stops at them)
    for (w, what) in [
        (0x1fc2_0c20, "fmadd h0, h1, h2, h3"),
        (0x4e42_0c20, "fmla v0.8h, v1.8h, v2.8h"),
        (0x5ef9_d820, "frecpe h0, h1"),
        (0x1ec2_fc20, "scvtf h0, w1, #1"),
    ] {
        assert!(matches!(lowered(w, what), Err(Fault::Unsupported(_))), "{what}");
    }
}

#[test]
fn dczid_el0_says_the_block_dc_zva_zeroes() {
    // mrs x0, dczid_el0: BS 4 (16 words, 64 bytes), DZP clear
    let text = lowered(0xd53b_00e0, "mrs x0, DCZID_EL0").unwrap();
    assert!(text.contains("const i64 0x4") && text.contains("set x0"), "{text}");
    // dc zva, x1: eight 8-byte stores from the 64-byte block's start
    let text = lowered(0xd50b_7421, "sys #3, c7, c4, #1, x1").unwrap();
    assert_eq!(text.matches("store").count(), 8, "{text}");
    assert!(text.contains("0xffffffffffffffc0"), "{text}");
}
