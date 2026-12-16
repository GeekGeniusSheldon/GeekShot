//! The writer's text, and (where clang is found) that LLVM accepts it.

use super::*;
use mir::{BlockId, Edge, Function};

/// A function with a loop, a call, a store, a BLR and a tail call: every path the writer has.
fn sample() -> Function {
    let mut f = Function::new(0x8000_1000);
    let b0 = f.start;
    let b1 = f.add_block(0x8000_1004);
    let x0 = f.push(b0, Op::Get(Loc::X(0)));
    let one = f.push(b0, Op::Const { ty: Type::I64, value: 1 });
    let sum = f.push(b0, Op::Bin(BinOp::Add, x0, one));
    f.push(b0, Op::Set(Loc::X(0), sum));
    f.push(b0, Op::Store { addr: sum, value: x0, space: Space::Guest, order: None });
    f.push(b0, Op::Mark { addr: sum, bytes: 8 });
    f.push(b0, Op::Call { target: 0x8000_2000 });
    f.terminate(b0, Term::Jump(Edge::new(Dest::Block(b1), false)));
    let x1 = f.push(b1, Op::Get(Loc::X(1)));
    f.push(b1, Op::CallIndirect { target: x1, usual: None });
    let z = f.push(b1, Op::Get(Loc::Flag(Flag::Z)));
    f.terminate(
        b1,
        Term::Branch {
            cond: z,
            then: Edge::new(Dest::Block(BlockId(0)), true),
            otherwise: Edge::new(Dest::Tail(0x8000_3000), false),
        },
    );
    f.verify().unwrap();
    f
}

#[test]
fn writes_the_abi_and_the_sync() {
    let mut m = Module::new(Options::default());
    m.add(&sample(), Runs::default());
    let text = m.finish();
    assert!(text.contains("define void @f_80001000(ptr noalias nocapture %c)"), "{text}");
    assert!(text.contains("declare void @f_80002000(ptr nocapture)"));
    assert!(text.contains("musttail call void @f_80003000(ptr %c)"));
    assert!(text.contains("call void @a64_icall_site"));
    assert!(text.contains("call void @a64_poll_cur()"));
    assert!(text.contains("@a64_gpu_pages"));
    // (sync.rs: x1 is read in b1 alone, after the call: its field is read once, after the call, and never written.
    // x0 is read at entry, written before the call (dirty) and read again after the BLR, which the loop back to b0
    // reads it after; the tail call spills nothing, as nothing is dirty after the BLR. Z is read after the BLR alone)
    let field = |offset: u64| text.matches(&format!("getelementptr inbounds i8, ptr %c, i64 {offset}\n")).count();
    assert_eq!(field(8), 1, "x1 read once, after the call:\n{text}");
    assert_eq!(field(0), 3, "x0 read at entry, spilled before the call, read after the BLR:\n{text}");
    assert_eq!(field(ctx::NZCV + 1), 1, "Z read after the BLR:\n{text}");
}

#[test]
fn a_function_without_calls_reads_what_it_reads_and_writes_back_what_it_writes() {
    let mut f = Function::new(0x8000_1000);
    let b = f.start;
    let x0 = f.push(b, Op::Get(Loc::X(0)));
    f.push(b, Op::Set(Loc::X(2), x0));
    f.terminate(b, Term::Return);
    let mut m = Module::new(Options::default());
    m.add(&f, Runs::default());
    let text = m.finish();
    let field = |offset: u64| text.matches(&format!("getelementptr inbounds i8, ptr %c, i64 {offset}\n")).count();
    assert_eq!((field(0), field(16)), (1, 1), "x0 read once, x2 written once:\n{text}");
    assert_eq!(text.matches("getelementptr inbounds i8, ptr %c").count(), 2, "nothing else synced:\n{text}");
}

#[test]
fn clang_accepts_it() {
    let Some(clang) = clang() else { return };
    let mut m = Module::new(Options::default());
    m.add(&sample(), Runs::default());
    m.add(&vector_sample(), Runs::default());
    let dir = std::env::temp_dir().join(format!("longshot-builder-llvm-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let ll = dir.join("t.ll");
    std::fs::write(&ll, m.finish()).unwrap();
    let out = std::process::Command::new(clang)
        .args(["-c", "-O1", "-Wno-override-module", "-mcx16"])
        .arg(&ll)
        .arg("-o")
        .arg(dir.join("t.o"))
        .output()
        .unwrap();
    let _ = std::fs::remove_dir_all(&dir);
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
}

#[test]
fn an_instrumented_module_counts_each_block_and_branch_and_registers_them() {
    let mut m = Module::instrumented(Options::default(), "lifted_007");
    m.add(&sample(), Runs { hash: 0xabc, ..Runs::default() });
    let counted = m.counted().to_vec();
    let text = m.finish();
    // (two blocks and b1's branch)
    assert_eq!(counted.len(), 1);
    let kinds: Vec<_> = counted[0].counters.iter().map(|&(c, i)| (c, i)).collect();
    assert_eq!(
        kinds,
        [
            (profile::Counter::Block(0x8000_1000), 0),
            (profile::Counter::Block(0x8000_1004), 1),
            (profile::Counter::Taken(0x8000_1004), 2)
        ]
    );
    assert_eq!(counted[0].hash, 0xabc);
    assert!(text.contains("@lsp.counts = internal global [3 x i64]"), "{text}");
    assert!(text.contains("call void @lsp_register(ptr @lsp.counts, i64 3, ptr @lsp.unit)"), "{text}");
    assert!(text.contains("c\"lifted_007\\00\""), "{text}");
    compiles(&text);
}

#[test]
fn a_watched_store_calls_the_hit_only_inside_the_range_and_registers_the_unit() {
    // (a guest store of 8 bytes, a float store of 4, a stack store, and another store in the next block)
    let mut f = Function::new(0x8000_5000);
    let b0 = f.start;
    let b1 = f.add_block(0x8000_5010);
    let x0 = f.push(b0, Op::Get(Loc::X(0)));
    let x1 = f.push(b0, Op::Get(Loc::X(1)));
    f.push(b0, Op::Store { addr: x0, value: x1, space: Space::Guest, order: None });
    let w = f.push(b0, Op::Cast(mir::Cast::Trunc, Type::I32, x1));
    let fl = f.push(b0, Op::Bitcast(Type::F32, w));
    f.push(b0, Op::Store { addr: x0, value: fl, space: Space::Guest, order: None });
    let sp = f.push(b0, Op::Get(Loc::Sp));
    f.push(b0, Op::Store { addr: sp, value: x1, space: Space::Stack, order: None });
    f.terminate(b0, Term::Jump(Edge::new(Dest::Block(b1), false)));
    let (y0, y1) = (f.push(b1, Op::Get(Loc::X(0))), f.push(b1, Op::Get(Loc::X(1))));
    let b = f.push(b1, Op::Cast(mir::Cast::Trunc, Type::I8, y1));
    f.push(b1, Op::Store { addr: y0, value: b, space: Space::Guest, order: None });
    f.terminate(b1, Term::Return);
    f.verify().unwrap();

    let mut plain = Module::new(Options::default());
    plain.add(&f, Runs::default());
    let plain = plain.finish();
    assert!(!plain.contains("watch"), "off, nothing of it:\n{plain}");

    let mut m = Module::new(Options { watch_stores: true, ..Options::default() });
    m.add(&f, Runs::default());
    let text = m.finish();
    let hits: Vec<&str> = text.lines().filter(|l| l.contains("call void @hos_watch_hit(")).collect();
    assert_eq!(hits.len(), 3, "the guest stores alone, not the stack's:\n{text}");
    let (e, b0pc, b1pc) = (0x8000_5000u64, 0x8000_5000u64, 0x8000_5010u64);
    assert!(
        hits[0].contains(&format!("(i64 {e}, i64 {b0pc}, i32 0, ")) && hits[0].contains(", i32 8, "),
        "{}",
        hits[0]
    );
    assert!(
        hits[1].contains(&format!("(i64 {e}, i64 {b0pc}, i32 1, ")) && hits[1].contains(", i32 4, "),
        "{}",
        hits[1]
    );
    assert!(
        hits[2].contains(&format!("(i64 {e}, i64 {b1pc}, i32 0, ")) && hits[2].contains(", i32 1, "),
        "{}",
        hits[2]
    );
    assert!(text.contains("@watch.range = internal global [2 x i64] zeroinitializer"), "{text}");
    assert!(text.contains("call void @hos_watch_register(ptr @watch.range)"), "{text}");
    assert!(text.contains("@llvm.global_ctors = appending global [1 x"), "{text}");
    compiles(&text);

    // (with the profile's counters too: one list of constructors)
    let mut both = Module::instrumented(Options { watch_stores: true, ..Options::default() }, "lifted_001");
    both.add(&f, Runs::default());
    let both = both.finish();
    assert!(both.contains("@llvm.global_ctors = appending global [2 x"), "{both}");
    assert_eq!(both.matches("@llvm.global_ctors").count(), 1, "{both}");
    compiles(&both);
}

#[test]
fn a_profile_gives_the_branch_its_weights_and_the_function_its_entries() {
    let mut counts = profile::Function { hash: 1, entries: 40, ..profile::Function::default() };
    counts.blocks.insert(0x8000_1004, 100);
    counts.taken.insert(0x8000_1004, 90);
    let mut m = Module::new(Options::default());
    m.add(&sample(), Runs { hash: 1, counts: Some(&counts), cold: false });
    let text = m.finish();
    assert!(text.contains("!{!\"function_entry_count\", i64 40}"), "{text}");
    assert!(text.contains("!{!\"branch_weights\", i32 90, i32 10}"), "{text}");
    compiles(&text);
    let mut cold = Module::new(Options::default());
    cold.add(&sample(), Runs { hash: 1, counts: None, cold: true });
    assert!(cold.finish().contains("(ptr noalias nocapture %c) #1 {"));
}

#[test]
fn a_branch_taken_more_often_than_its_block_ran_keeps_its_weights_in_32_bits() {
    let weights = |n: u64, t: u64| {
        let mut counts = profile::Function { hash: 1, entries: 1, ..profile::Function::default() };
        counts.blocks.insert(0x8000_1004, n);
        counts.taken.insert(0x8000_1004, t);
        let mut m = Module::new(Options::default());
        m.add(&sample(), Runs { hash: 1, counts: Some(&counts), cold: false });
        let text = m.finish();
        // (the branch's: not the polls' and the fast paths' fixed `2000, 1` and `1, 2000`)
        let w = text
            .lines()
            .filter_map(|l| l.split_once("!\"branch_weights\", i32 "))
            .map(|(_, w)| w)
            .find(|w| !w.contains("2000"))
            .expect("the branch's weights");
        let (a, b) = w.trim_end_matches('}').split_once(", i32 ").unwrap();
        let (a, b): (u64, u64) = (a.parse().unwrap(), b.parse().unwrap());
        assert!(a + b <= i32::MAX as u64, "n {n} t {t}: {a} {b}");
        (a, b)
    };
    // (a taken count past its block's, as racing counters give: the branch always taken)
    assert_eq!(weights(100, 130), (100, 0));
    // (past 32 bits, with the taken count past the block's: scaled from the larger, fitting)
    let (a, b) = weights(3 << 31, 5 << 31);
    assert!(a > 0 && b == 0);
    let (a, b) = weights(3 << 31, 1 << 31);
    assert!(a > 0 && b > a);
}

/// Where clang is found, that it compiles `text` at -O1.
/// The clang the tests compile with; a test fails without one, unless `LONGSHOT_NO_CLANG=1` says to pass over what
/// needs it.
pub(crate) fn clang() -> Option<&'static str> {
    let found = ["clang", "clang-23"]
        .into_iter()
        .find(|c| std::process::Command::new(c).arg("--version").output().is_ok_and(|o| o.status.success()));
    if found.is_none() && std::env::var("LONGSHOT_NO_CLANG").as_deref() != Ok("1") {
        panic!("no clang to compile the lifted IR with (LONGSHOT_NO_CLANG=1 passes over these checks)");
    }
    found
}

pub(crate) fn compiles(text: &str) {
    let Some(clang) = clang() else { return };
    // (a folder of each call's own: tests run at once)
    static NEXT: std::sync::atomic::AtomicUsize = std::sync::atomic::AtomicUsize::new(0);
    let n = NEXT.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    let dir = std::env::temp_dir().join(format!("longshot-builder-llvm-p{}-{n}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let ll = dir.join("t.ll");
    std::fs::write(&ll, text).unwrap();
    let out = std::process::Command::new(clang)
        .args(["-c", "-O1", "-Wno-override-module", "-mcx16"])
        .arg(&ll)
        .arg("-o")
        .arg(dir.join("t.o"))
        .output()
        .unwrap();
    let _ = std::fs::remove_dir_all(&dir);
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
}

/// A function with every float and vector operation: V registers, casts, shuffles, intrinsics and a table.
fn vector_sample() -> Function {
    use mir::{Elem, FBinOp, FCast, FPred, FUnOp, Reduce, Table, V128};
    let mut f = Function::new(0x8000_4000);
    let b = f.start;
    let v0 = f.push(b, Op::Get(Loc::V(0)));
    let v1 = f.push(b, Op::Get(Loc::V(1)));
    let f4 = Type::Vec(4, Elem::F32);
    let a = f.push(b, Op::Bitcast(f4, v0));
    let c = f.push(b, Op::Bitcast(f4, v1));
    let sum = f.push(b, Op::FBin(FBinOp::Add, a, c));
    // (a constant splat as an intrinsic's operand: written as a literal)
    let two = f.push(b, Op::Const { ty: Type::I32, value: 0x4000_0000 });
    let two = f.push(b, Op::Bitcast(Type::F32, two));
    let two = f.push(b, Op::Splat(f4, two));
    let fma = f.push(b, Op::Fma(sum, a, two));
    let root = f.push(b, Op::FUn(FUnOp::Sqrt, fma));
    let rounded = f.push(b, Op::FUn(FUnOp::RoundEven, root));
    let nan = f.push(b, Op::FCmp(FPred::Uno, rounded, rounded));
    let picked = f.push(b, Op::Select(nan, a, rounded));
    let ints = f.push(b, Op::FCast(FCast::ToSigned, Type::Vec(4, Elem::I32), picked));
    let back = f.push(b, Op::FCast(FCast::FromUnsigned, f4, ints));
    let wide = f.push(b, Op::Shuffle(back, back, vec![0, 1]));
    let wide = f.push(b, Op::FCast(FCast::Ext, Type::Vec(2, Elem::F64), wide));
    let i = f.push(b, Op::Bitcast(Type::Vec(4, Elem::I32), v0));
    let sat = f.push(b, Op::Bin(BinOp::SAddSat, i, ints));
    let not = f.push(b, Op::Un(UnOp::Not, sat));
    let pop = f.push(b, Op::Un(UnOp::Ctpop, not));
    let lane = f.push(b, Op::Extract(pop, 3));
    let total = f.push(b, Op::Reduce(Reduce::Add, pop));
    let mixed = f.push(b, Op::Bin(BinOp::Add, lane, total));
    let byte = f.push(b, Op::Cast(mir::Cast::Trunc, Type::I8, mixed));
    let looked = f.push(b, Op::Lookup(Table::AesSbox, byte));
    let splat = f.push(b, Op::Splat(Type::Vec(16, Elem::I8), looked));
    let s = f.push(b, Op::Bitcast(V128, splat));
    let d = f.push(b, Op::Bitcast(V128, wide));
    let e = f.push(b, Op::Extract(d, 0));
    let s = f.push(b, Op::Insert(s, 1, e));
    f.push(b, Op::Set(Loc::V(2), s));
    f.terminate(b, Term::Return);
    f.verify().unwrap();
    f
}

#[test]
fn writes_vectors() {
    let mut m = Module::new(Options::default());
    m.add(&vector_sample(), Runs::default());
    let text = m.finish();
    assert!(text.contains("<float 0x4000000000000000, float 0x4000000000000000"), "{text}");
    assert!(text.contains("@llvm.fptosi.sat.v4i32.v4f32"), "{text}");
    assert!(text.contains("@lifter.aes_sbox = private unnamed_addr constant [256 x i8] c\"\\63\\7C"), "{text}");
    assert!(text.contains(&format!("getelementptr inbounds i8, ptr %c, i64 {}\n", ctx::VREG + 32)), "{text}");
}

#[test]
fn a_call_gives_back_the_callee_saved_registers() {
    // x19 and x0 read after a call, nothing before it: x0 is the callee's to change, x19 is not (sync.rs)
    let mut f = Function::new(0x8000_1000);
    let b = f.start;
    f.push(b, Op::Call { target: 0x8000_2000 });
    let x19 = f.push(b, Op::Get(Loc::X(19)));
    let x0 = f.push(b, Op::Get(Loc::X(0)));
    let s = f.push(b, Op::Bin(BinOp::Add, x19, x0));
    f.push(b, Op::Set(Loc::X(1), s));
    f.terminate(b, Term::Return);
    let field =
        |text: &str, offset: u64| text.matches(&format!("getelementptr inbounds i8, ptr %c, i64 {offset}\n")).count();
    let mut m = Module::new(Options::default());
    m.add(&f, Runs::default());
    let text = m.finish();
    let entry = text.split("call void @f_80002000").next().unwrap();
    assert_eq!(field(entry, 19 * 8), 1, "x19 read before the call, at entry:\n{text}");
    assert_eq!(field(&text, 19 * 8), 1, "and not again after it:\n{text}");
    assert_eq!(field(entry, 0), 0, "x0 not read before the call:\n{text}");
    assert_eq!(field(&text, 0), 1, "x0 read after it:\n{text}");
    let mut all = Module::new(Options { callee_saved: false, ..Options::default() });
    all.add(&f, Runs::default());
    let text = all.finish();
    assert_eq!(field(&text, 19 * 8), 1, "without the rule, x19 is read after the call alone:\n{text}");
    assert_eq!(field(text.split("call void @f_80002000").next().unwrap(), 19 * 8), 0);
}

/// A function of one fast path, and its helper: `a + b` of V0's and V1's low singles, the helper's `b` when NaN.
fn checked_sample(entry: u64) -> Function {
    use mir::{FBinOp, FPred, Helper};
    let mut body = Function::new(0);
    let hb = body.start;
    let p0 = body.push(hb, Op::Param { index: 0, ty: Type::F32 });
    let p1 = body.push(hb, Op::Param { index: 1, ty: Type::F32 });
    let sum = body.push(hb, Op::FBin(FBinOp::Add, p0, p1));
    let nan = body.push(hb, Op::FCmp(FPred::Uno, sum, sum));
    let r = body.push(hb, Op::Select(nan, p1, sum));
    body.terminate(hb, Term::Return);
    let helper =
        Helper { name: "lifter.test.add".into(), params: vec![Type::F32, Type::F32], body, result: r, mid: None };

    let mut f = Function::new(entry);
    let h = f.add_helper(helper);
    let b = f.start;
    let mut single = |n: u8| {
        let v = f.push(b, Op::Get(Loc::V(n)));
        let lo = f.push(b, Op::Extract(v, 0));
        let lo = f.push(b, Op::Cast(mir::Cast::Trunc, Type::I32, lo));
        f.push(b, Op::Bitcast(Type::F32, lo))
    };
    let (x, y) = (single(0), single(1));
    let fast = f.push(b, Op::FBin(FBinOp::Add, x, y));
    let tiny = f.push(b, Op::FClass(mir::FClass::NanOrSubnormal, fast));
    let nan = f.push(b, Op::FCmp(FPred::Uno, fast, fast));
    let slow = f.push(b, Op::Bin(BinOp::Or, tiny, nan));
    let r = f.push(b, Op::Checked { fast, slow, helper: h, args: vec![x, y] });
    let bits = f.push(b, Op::Bitcast(Type::I32, r));
    let bits = f.push(b, Op::Cast(mir::Cast::Zext, Type::I64, bits));
    let zero = f.push(b, Op::Const { ty: Type::I128, value: 0 });
    let zero = f.push(b, Op::Bitcast(mir::V128, zero));
    let v = f.push(b, Op::Insert(zero, 0, bits));
    f.push(b, Op::Set(Loc::V(2), v));
    f.terminate(b, Term::Return);
    f.verify().unwrap();
    f
}

/// A helper of `params`, its body `f(params' values)` (one block).
fn helper_of(
    name: &str,
    params: &[Type],
    body_of: impl FnOnce(&mut Function, mir::BlockId, &[mir::Value]) -> mir::Value,
) -> mir::Helper {
    let mut body = Function::new(0);
    let b = body.start;
    let ps: Vec<mir::Value> =
        params.iter().enumerate().map(|(i, &ty)| body.push(b, Op::Param { index: i as u8, ty })).collect();
    let result = body_of(&mut body, b, &ps);
    body.terminate(b, Term::Return);
    mir::Helper { name: name.into(), params: params.to_vec(), body, result, mid: None }
}

/// A function of one float add of `ty` (a single, or a vector of two: V0's and V1's low bits) with its slow path, the
/// helper's (`lifter.fp.add.*`: its second operand where the sum is a NaN), and with `mid` a middle path (its test: any
/// subnormal; its value: the sum's first operand where it is a NaN). What they compute does not matter here: how the
/// writer calls them does.
fn mid_sample(entry: u64, ty: Type, mid: bool) -> Function {
    use mir::{FBinOp, FClass, FPred};
    let spell = if ty == Type::F32 { "f32" } else { "v2f32" };
    let params = [ty, ty, Type::I64];
    let nan_or = |which: usize| {
        move |f: &mut Function, b: mir::BlockId, p: &[mir::Value]| {
            let sum = f.push(b, Op::FBin(FBinOp::Add, p[0], p[1]));
            let nan = f.push(b, Op::FCmp(FPred::Uno, sum, sum));
            f.push(b, Op::Select(nan, p[which], sum))
        }
    };
    let mut helper = helper_of(&format!("lifter.fp.add.{spell}.{spell}.i64"), &params, nan_or(1));
    if mid {
        let test = helper_of(&format!("lifter.fp.mid.subnormal.{spell}.{spell}.{spell}"), &[ty, ty, ty], |f, b, p| {
            let mut any = None;
            for &x in p {
                let t = f.push(b, Op::FClass(FClass::Subnormal, x));
                let t = if ty.is_vector() { f.push(b, Op::Reduce(mir::Reduce::Or, t)) } else { t };
                any = Some(any.map_or(t, |a| f.push(b, Op::Bin(BinOp::Or, a, t))));
            }
            any.unwrap()
        });
        let value = helper_of(&format!("lifter.fp.mid.add.{spell}.{spell}.i64"), &params, nan_or(0));
        helper.mid = Some(Box::new(mir::Mid { test, value }));
    }
    let mut f = Function::new(entry);
    let h = f.add_helper(helper);
    let b = f.start;
    let mut operand = |n: u8| {
        let v = f.push(b, Op::Get(Loc::V(n)));
        let lo = f.push(b, Op::Extract(v, 0));
        if ty == Type::F32 {
            let lo = f.push(b, Op::Cast(mir::Cast::Trunc, Type::I32, lo));
            f.push(b, Op::Bitcast(Type::F32, lo))
        } else {
            f.push(b, Op::Bitcast(ty, lo))
        }
    };
    let (x, y) = (operand(0), operand(1));
    let fpcr = f.push(b, Op::Get(Loc::Fpcr));
    let fast = f.push(b, Op::FBin(FBinOp::Add, x, y));
    let tiny = f.push(b, Op::FClass(FClass::NanOrSubnormal, fast));
    let slow = if ty.is_vector() { f.push(b, Op::Reduce(mir::Reduce::Or, tiny)) } else { tiny };
    let r = f.push(b, Op::Checked { fast, slow, helper: h, args: vec![x, y, fpcr] });
    let bits = f.push(b, Op::Bitcast(if ty == Type::F32 { Type::I32 } else { Type::I64 }, r));
    let bits = if ty == Type::F32 { f.push(b, Op::Cast(mir::Cast::Zext, Type::I64, bits)) } else { bits };
    let zero = f.push(b, Op::Const { ty: Type::I128, value: 0 });
    let zero = f.push(b, Op::Bitcast(mir::V128, zero));
    let v = f.push(b, Op::Insert(zero, 0, bits));
    f.push(b, Op::Set(Loc::V(2), v));
    f.terminate(b, Term::Return);
    f.verify().unwrap();
    f
}

#[test]
#[cfg(debug_assertions)]
#[should_panic(expected = "two helpers named lifter.test.k compute differently")]
fn two_helpers_of_one_name_computing_differently_stop_the_writer() {
    // (a name is written once: a second function's helper of that name and another body would be written as the first)
    let with = |entry: u64, value: u128| {
        let helper = helper_of("lifter.test.k", &[], |f, b, _| {
            let k = f.push(b, Op::Const { ty: Type::I32, value });
            f.push(b, Op::Bitcast(Type::F32, k))
        });
        let mut f = Function::new(entry);
        let h = f.add_helper(helper);
        let b = f.start;
        let x0 = f.push(b, Op::Get(Loc::X(0)));
        let lo = f.push(b, Op::Cast(mir::Cast::Trunc, Type::I32, x0));
        let fast = f.push(b, Op::Bitcast(Type::F32, lo));
        let slow = f.push(b, Op::FCmp(mir::FPred::Uno, fast, fast));
        let r = f.push(b, Op::Checked { fast, slow, helper: h, args: vec![] });
        let bits = f.push(b, Op::Bitcast(Type::I32, r));
        let bits = f.push(b, Op::Cast(mir::Cast::Zext, Type::I64, bits));
        f.push(b, Op::Set(Loc::X(1), bits));
        f.terminate(b, Term::Return);
        f.verify().unwrap();
        f
    };
    let mut m = Module::new(Options::default());
    m.add(&with(0x8000_9000, 0x3f80_0000), Runs::default());
    m.add(&with(0x8000_a000, 0x3f80_0000), Runs::default());
    m.add(&with(0x8000_b000, 0x4000_0000), Runs::default());
}

#[test]
fn a_fast_path_whose_helper_takes_no_arguments_is_written() {
    // (the operands a middle path tests are taken only for one: a helper of no parameters is no float operation's,
    // and the writer must not read past its arguments)
    let helper = helper_of("lifter.test.k", &[], |f, b, _| {
        let k = f.push(b, Op::Const { ty: Type::I32, value: 0x3f80_0000 });
        f.push(b, Op::Bitcast(Type::F32, k))
    });
    let mut f = Function::new(0x8000_9000);
    let h = f.add_helper(helper);
    let b = f.start;
    let x0 = f.push(b, Op::Get(Loc::X(0)));
    let lo = f.push(b, Op::Cast(mir::Cast::Trunc, Type::I32, x0));
    let fast = f.push(b, Op::Bitcast(Type::F32, lo));
    let slow = f.push(b, Op::FCmp(mir::FPred::Uno, fast, fast));
    let r = f.push(b, Op::Checked { fast, slow, helper: h, args: vec![] });
    let bits = f.push(b, Op::Bitcast(Type::I32, r));
    let bits = f.push(b, Op::Cast(mir::Cast::Zext, Type::I64, bits));
    f.push(b, Op::Set(Loc::X(1), bits));
    f.terminate(b, Term::Return);
    f.verify().unwrap();
    let mut m = Module::new(Options::default());
    m.add(&f, Runs::default());
    let text = m.finish();
    assert!(text.contains("call float @lifter.test.k()"), "{text}");
    compiles(&text);
}

#[test]
fn a_middle_path_is_tested_then_inline_and_the_helper_called_only_past_it() {
    for ty in [Type::F32, Type::Vec(2, mir::Elem::F32)] {
        let t = llvm_type(ty);
        let spell = if ty == Type::F32 { "f32" } else { "v2f32" };
        // (two functions with the middle path, one without it, in one module: each helper written once)
        let mut m = Module::new(Options::default());
        m.add(&mid_sample(0x8000_5000, ty, true), Runs::default());
        m.add(&mid_sample(0x8000_6000, ty, true), Runs::default());
        m.add(&mid_sample(0x8000_7000, ty, false), Runs::default());
        let text = m.finish();
        let test = format!("@lifter.fp.mid.subnormal.{spell}.{spell}.{spell}");
        let value = format!("@lifter.fp.mid.add.{spell}.{spell}.i64");
        let full = format!("@lifter.fp.add.{spell}.{spell}.i64");
        assert_eq!(text.matches(&format!("define internal i1 {test}({t} %p0, {t} %p1, {t} %p2) #5 {{")).count(), 1);
        assert_eq!(text.matches(&format!("define internal {t} {value}({t} %p0, {t} %p1, i64 %p2) #5 {{")).count(), 1);
        assert_eq!(text.matches(&format!("define internal {t} {full}({t} %p0, {t} %p1, i64 %p2) #2 {{")).count(), 1);
        assert_eq!(text.matches(&format!("= call i1 {test}(")).count(), 2, "{text}");
        assert_eq!(text.matches(&format!("= call {t} {value}(")).count(), 2, "{text}");
        assert_eq!(text.matches(&format!("= call {t} {full}(")).count(), 3, "{text}");
        assert!(text.contains("attributes #5 = { nounwind willreturn alwaysinline memory(none) }"), "{text}");
        assert!(text.contains("attributes #6 = { nounwind willreturn memory(none) }"), "{text}");
        // (the test reads the operands and the fast value through an empty asm, in a vector register: a single as it
        // is, a vector of two singles as a double)
        let carrier = if ty == Type::F32 { "float" } else { "double" };
        assert_eq!(text.matches(&format!("= call {carrier} asm \"\", \"=x,0\"({carrier} ")).count(), 6, "{text}");
        // (three ways into the join with the middle path, two without)
        // (in each function with it: the test, then the branch to the full path or the middle one; the middle one's
        // value and then the join, with no call of the helper on the way; the helper only on the full path)
        for entry in ["80005000", "80006000"] {
            let body = text.split(&format!("@f_{entry}(")).nth(1).unwrap().split("\n}").next().unwrap();
            let at = |what: &str| body.find(what).unwrap_or_else(|| panic!("{what} in f_{entry}:\n{body}"));
            let (test_at, value_at, full_at) =
                (at(&format!("call i1 {test}(")), at(&format!("call {t} {value}(")), at(&format!("call {t} {full}(")));
            assert!(test_at < value_at && value_at < full_at, "{body}");
            let mid_block = &body[test_at..full_at];
            let (branch, rest) = mid_block.split_once("\n  br i1 ").unwrap();
            assert!(!branch.contains(&full) && !rest.contains(&full), "{body}");
            // (`br i1 %test, label %<full>, label %<middle>`: the test true takes the helper)
            let labels: Vec<&str> =
                rest.lines().next().unwrap().split("label %").skip(1).map(|l| l.split(',').next().unwrap()).collect();
            let [full_label, mid_label] = labels[..] else { panic!("{body}") };
            // (a block: its label's line to the next label's; it ends in its branch)
            let block = |label: &str| -> Vec<&str> {
                let from = body.split(&format!("\n{label}:\n")).nth(1).unwrap_or_else(|| panic!("{label}:\n{body}"));
                from.lines().take_while(|l| !l.ends_with(':')).collect()
            };
            let (mid_block, full_block) = (block(mid_label), block(full_label));
            // (the middle path: its value, no helper's call, and straight to the join, where the phi takes it)
            assert!(mid_block.iter().any(|l| l.contains(&format!("call {t} {value}("))), "{mid_block:?}");
            assert!(!mid_block.iter().any(|l| l.contains(&full)), "{mid_block:?}");
            let join =
                mid_block.last().unwrap().strip_prefix("  br label %").unwrap_or_else(|| panic!("{mid_block:?}"));
            assert!(!join.contains(' '), "{mid_block:?}");
            assert!(full_block.iter().any(|l| l.contains(&format!("call {t} {full}("))), "{full_block:?}");
            assert_eq!(full_block.last().unwrap(), &format!("  br label %{join}"), "{full_block:?}");
            let phi = block(join).into_iter().find(|l| l.contains("= phi ")).unwrap();
            // (and the values: the branch on the test's result, the phi taking the middle value from the middle block
            // and the helper's from the full one)
            let result_of = |lines: &[&str], callee: &str| -> String {
                let l = lines.iter().find(|l| l.contains(&format!(" {callee}("))).unwrap();
                l.trim().split(" = ").next().unwrap().to_string()
            };
            let test_line = body.lines().find(|l| l.contains(&format!("call i1 {test}("))).unwrap();
            let test_result = test_line.trim().split(" = ").next().unwrap();
            assert!(rest.starts_with(&format!("{test_result}, label %")), "{rest}");
            let (m, r) = (result_of(&mid_block, &value), result_of(&full_block, &full));
            assert!(phi.contains(&format!("[ {m}, %{mid_label} ]")), "{phi}");
            assert!(phi.contains(&format!("[ {r}, %{full_label} ]")), "{phi}");
            // (what the test reads: through the empty asm, the helper's operands (its arguments but FPCR) and the fast
            // value (the phi's first), in that order; a vector of two singles through a double, there and back)
            let full_line = full_block.iter().find(|l| l.contains(&full)).unwrap();
            let mut expect: Vec<String> = full_line
                .split('(')
                .nth(1)
                .unwrap()
                .split(", ")
                .take(2)
                .map(|a| a.rsplit(' ').next().unwrap().to_string())
                .collect();
            expect.push(phi.split("[ ").nth(1).unwrap().split(',').next().unwrap().to_string());
            let slow: Vec<&str> = body[..test_at].lines().rev().take_while(|l| !l.ends_with(':')).collect();
            let slow: Vec<&str> = slow.into_iter().rev().collect();
            let mut read = Vec::new();
            for l in slow.iter().filter(|l| l.contains("asm \"\", \"=x,0\"")) {
                let input = l.split("=x,0\"(").nth(1).unwrap().split(')').next().unwrap();
                let input = input.rsplit(' ').next().unwrap().to_string();
                let out = l.trim().split(" = ").next().unwrap();
                // (through a bitcast: its source, and the cast back of the asm's result)
                let source = slow
                    .iter()
                    .find(|b| b.trim().starts_with(&format!("{input} = bitcast ")))
                    .map(|b| b.split(" to ").next().unwrap().rsplit(' ').next().unwrap().to_string());
                let given = slow
                    .iter()
                    .find(|b| b.contains(&format!(" bitcast {carrier} {out} to ")))
                    .map(|b| b.trim().split(" = ").next().unwrap().to_string());
                read.push((source.unwrap_or(input), given.unwrap_or(out.to_string())));
            }
            assert_eq!(read.iter().map(|r| r.0.clone()).collect::<Vec<_>>(), expect, "{body}");
            let test_args: Vec<String> = test_line
                .split('(')
                .nth(1)
                .unwrap()
                .trim_end_matches(')')
                .split(", ")
                .map(|a| a.rsplit(' ').next().unwrap().to_string())
                .collect();
            assert_eq!(test_args, read.iter().map(|r| r.1.clone()).collect::<Vec<_>>(), "{body}");
        }
        let phis: Vec<&str> = text.lines().filter(|l| l.contains(&format!("= phi {t} "))).collect();
        assert_eq!(phis.len(), 3, "{text}");
        assert_eq!(phis.iter().filter(|l| l.matches("], [").count() == 2).count(), 2, "{phis:?}");
        compiles(&text);
        // (a module without a middle path has none of its text)
        let mut plain = Module::new(Options { count_checks: true, ..Options::default() });
        plain.add(&mid_sample(0x8000_7000, ty, false), Runs::default());
        let plain = plain.finish();
        for absent in ["lifter.fp.mid", "#5", "#6", "asm", "lifter_mid_checks"] {
            assert!(!plain.contains(absent), "{absent}: {plain}");
        }
        // (counted: the middle path's runs too)
        let mut counted = Module::new(Options { count_checks: true, ..Options::default() });
        counted.add(&mid_sample(0x8000_5000, ty, true), Runs::default());
        let text = counted.finish();
        assert!(text.contains("@lifter_mid_checks = external global i64"), "{text}");
        assert_eq!(text.matches("load i64, ptr @lifter_mid_checks").count(), 1, "{text}");
        compiles(&text);
    }
}

#[test]
fn a_fast_path_branches_around_its_helper_written_once_per_module() {
    let mut m = Module::new(Options::default());
    m.add(&checked_sample(0x8000_5000), Runs::default());
    m.add(&checked_sample(0x8000_6000), Runs::default());
    let text = m.finish();
    assert_eq!(text.matches("define internal float @lifter.test.add(float %p0, float %p1) #2 {").count(), 1, "{text}");
    assert_eq!(text.matches("call float @lifter.test.add(float %v").count(), 2, "{text}");
    assert!(text.contains("@llvm.is.fpclass.f32(float %v"), "{text}");
    assert!(text.contains("phi float [ %v"), "{text}");
    assert!(text.contains("!{!\"branch_weights\", i32 1, i32 2000}"), "{text}");
    assert!(text.contains("attributes #2 = { nounwind willreturn noinline cold optsize memory(none) }"), "{text}");
    compiles(&text);
    let mut counted = Module::new(Options { count_checks: true, ..Options::default() });
    counted.add(&checked_sample(0x8000_5000), Runs::default());
    let text = counted.finish();
    assert!(text.contains("load i64, ptr @lifter_slow_checks"), "{text}");
    compiles(&text);
}

#[test]
fn a_piece_edge_that_polls_polls() {
    // (a piece whose back edge to its own loop head, in another piece, is a polled piece edge)
    for poll in [true, false] {
        let mut f = Function::new(0x8000_1000);
        f.pieces = Some(mir::Pieces { base: "f_80001000".into(), index: 1 });
        let b0 = f.start;
        let x0 = f.push(b0, Op::Get(Loc::X(0)));
        f.push(b0, Op::Set(Loc::X(1), x0));
        f.terminate(b0, Term::Jump(Edge::new(Dest::Piece { piece: 2, entry: 0 }, poll)));
        f.verify().unwrap();
        let mut m = Module::new(Options::default());
        m.add(&f, Runs::default());
        // (the other piece, in the same module in a lift)
        let text = m.finish() + "declare void @f_80001000.p2(ptr)\n";
        let polls = text.contains("call void @a64_poll_cur()");
        assert_eq!(polls, poll, "{text}");
        assert!(text.contains("musttail call void @f_80001000.p2(ptr %c)"), "{text}");
        compiles(&text);
    }
}

#[test]
fn a_mark_on_the_gpu_bitmap_asks_for_both_its_pages() {
    // (a shared mark spans up to 4 KB: it may start on a page the GPU does not map and end on one it does)
    let mut f = Function::new(0x8000_1000);
    let b0 = f.start;
    let a = f.push(b0, Op::Get(Loc::X(0)));
    f.push(b0, Op::Mark { addr: a, bytes: 4096 });
    f.terminate(b0, Term::Return);
    f.verify().unwrap();
    let mut m = Module::new(Options { mark_bitmap: true, ..Options::default() });
    m.add(&f, Runs::default());
    let text = m.finish();
    assert_eq!(text.matches("getelementptr inbounds i8, ptr @a64_gpu_pages").count(), 2, "{text}");
    assert_eq!(text.matches("ptr @a64_dirty, i64").count(), 3, "one mark of two pages and its group's summary: {text}");
    summary_stored_last(&text, Options::default().dirty_pages);
    compiles(&text);
}

/// In each function of `text`, the marks' summary byte is stored after both page marks, each a release store: its pointer
/// is the one indexed by the first page's group plus the marks' count (`dirty_pages`). The first page is the mark's
/// address's own (`lshr` 12 of the address whose `add` of the mark's length less one gives the last page's), masked.
fn summary_stored_last(text: &str, dirty_pages: u64) {
    for body in text.split("define ").skip(1) {
        let lines: Vec<&str> = body.lines().map(str::trim).collect();
        let def = |rhs: &str| lines.iter().find_map(|l| l.strip_suffix(rhs)?.strip_suffix(" = "));
        let addr = lines.iter().find_map(|l| {
            let (end, rest) = l.split_once(" = add i64 ")?;
            lines
                .iter()
                .any(|m| m.ends_with(&format!("= lshr i64 {end}, 12")))
                .then(|| rest.split_once(", ").map(|(a, _)| a))?
        });
        let addr = addr.unwrap_or_else(|| panic!("no mark's address: {body}"));
        let first = def(&format!("lshr i64 {addr}, 12")).unwrap_or_else(|| panic!("no first page from {addr}: {body}"));
        let first_page = lines
            .iter()
            .find_map(|l| l.split_once(&format!(" = and i64 {first}, ")).map(|(p, _)| p))
            .unwrap_or_else(|| panic!("no first page masked from {first}: {body}"));
        let group = def(&format!("lshr i64 {first_page}, 8"));
        let group = group.unwrap_or_else(|| panic!("no group computed from the first page {first_page}: {body}"));
        let sum_at = body
            .lines()
            .find_map(|l| l.trim().strip_suffix(&format!("add i64 {group}, {dirty_pages}"))?.strip_suffix(" = "));
        let sum_at = sum_at.unwrap_or_else(|| panic!("no summary index from {group}: {body}"));
        let sum_p = body
            .lines()
            .find_map(|l| l.trim().strip_suffix(&format!("ptr @a64_dirty, i64 {sum_at}"))?.split_once(" = "))
            .map(|(p, _)| p);
        let sum_p = sum_p.unwrap_or_else(|| panic!("no summary pointer from {sum_at}: {body}"));
        let stores: Vec<&str> =
            body.lines().map(str::trim).filter(|l| l.starts_with("store atomic i8 1, ptr ")).collect();
        assert_eq!(stores.len(), 3, "two marks and the summary: {body}");
        assert_eq!(
            stores[2],
            format!("store atomic i8 1, ptr {sum_p} release, align 1"),
            "the summary's store last: {body}"
        );
        assert!(stores[..2].iter().all(|s| s.contains(" release") && !s.contains(&format!("ptr {sum_p} "))), "{body}");
    }
}

#[test]
fn a_table_of_fewer_pages_than_a_group_still_holds_its_group_s_byte() {
    // (a mark of page 0 stores its group's byte at index dirty_pages: the table declared holds it)
    let opts = Options { polls: false, mark_bitmap: false, dirty_pages: 128, ..Options::default() };
    let text = Module::new(opts).finish();
    assert!(text.contains("@a64_dirty = external global [129 x i8]"), "{text}");
    let opts = Options { polls: false, mark_bitmap: false, dirty_pages: 4096 + 1, ..Options::default() };
    let text = Module::new(opts).finish();
    assert!(text.contains("@a64_dirty = external global [4114 x i8]"), "{text}");
}

#[test]
fn the_smaller_marks_read_the_bitmap_a_byte_at_a_time() {
    // (a bitmap of 8 pages is one byte: a wider load at its last page would read past it)
    for slim in [Slim { marks: true, ..Slim::default() }, Slim { mark_calls: true, ..Slim::default() }] {
        let mut m =
            Module::new(Options { polls: false, mark_bitmap: true, dirty_pages: 8, slim, ..Options::default() });
        let mut f = Function::new(0x8000_1000);
        let b0 = f.start;
        let a = f.push(b0, Op::Get(Loc::X(0)));
        f.push(b0, Op::Mark { addr: a, bytes: 8 });
        f.terminate(b0, Term::Return);
        f.verify().unwrap();
        m.add(&f, Runs::default());
        let text = m.finish();
        assert!(text.contains("@a64_gpu_pages = external global [1 x i8]"), "{text}");
        let reads: Vec<&str> =
            text.lines().filter(|l| l.contains("getelementptr") && l.contains("@a64_gpu_pages")).collect();
        assert!(
            !reads.is_empty() && reads.iter().all(|l| l.contains("inbounds i8, ptr @a64_gpu_pages")),
            "{slim:?}: {reads:?}"
        );
        // (and each load through those addresses is a byte's)
        let at: Vec<&str> = reads.iter().filter_map(|l| l.trim().split(" = ").next()).collect();
        let loads: Vec<&str> = text
            .lines()
            .filter(|l| {
                l.contains(" load ")
                    && at.iter().any(|a| l.contains(&format!("ptr {a},")) || l.contains(&format!("ptr {a} ")))
            })
            .collect();
        assert!(
            loads.len() == at.len()
                && loads.iter().all(|l| l.contains("load atomic i8, ptr") && l.contains(" unordered")),
            "{slim:?}: {loads:?}"
        );
    }
}

#[test]
fn a_wider_mark_than_two_pages_keeps_the_test_of_its_first_and_last_pages() {
    // (Slim's marks ask the bitmap for the first page alone, which answers for two pages: a mark of 4 KB and a byte at
    // most. A wider one, which mir::verify takes, is tested on its first and its last page as without Slim)
    let bitmap_reads = |slim: Slim, bytes: u32| {
        let mut m =
            Module::new(Options { polls: false, mark_bitmap: true, dirty_pages: 4096, slim, ..Options::default() });
        let mut f = Function::new(0x8000_1000);
        let b0 = f.start;
        let a = f.push(b0, Op::Get(Loc::X(0)));
        f.push(b0, Op::Mark { addr: a, bytes });
        f.terminate(b0, Term::Return);
        f.verify().unwrap();
        m.add(&f, Runs::default());
        let text = m.finish();
        let body = &text[text.find("@f_80001000(").unwrap()..];
        // (its instructions, without the define line's attributes)
        let body = body[body.find('{').unwrap()..body.find("\n}").unwrap()].to_string();
        (body.matches("getelementptr inbounds i8, ptr @a64_gpu_pages").count(), body.contains("@lifter.mark("), body)
    };
    let marks = Slim { marks: true, ..Slim::default() };
    // (the same instructions as the unswitched build's, which read its first page's bit and its last page's)
    assert_eq!(
        bitmap_reads(marks, 4098).2,
        bitmap_reads(Slim::default(), 4098).2,
        "a 4,098-byte mark with Slim's marks"
    );
    assert_eq!(bitmap_reads(marks, 4098).0, 2);
    // (the control: up to 4 KB and a byte, the first page alone, in the helper)
    let (reads, helper, _) = bitmap_reads(marks, 4097);
    assert_eq!((reads, helper), (1, true));
}

#[test]
fn a_mark_sets_its_pages_then_its_first_page_s_group_byte() {
    // (the marks' summary, rt/a64.h A64_DIRTY_SUM: after the marks in the same table, a byte per 256 pages; a mark sets the
    // byte of its first page's group alone, which answers for the next group's first page too: host/rx_backend.c)
    let Some(clang) = clang() else { return };
    if !(cfg!(target_arch = "x86_64") && cfg!(target_os = "linux")) {
        return;
    }
    // (each of the lift's paths: without the GPU page bitmap; with it, every page a GPU page; and the smaller marks
    // (Slim), which test the first page alone, inline or in their helper)
    let (marks, off) = (Slim { marks: true, ..Slim::default() }, Slim::default());
    let calls = Slim { mark_calls: true, ..off };
    for (n, (mark_bitmap, slim)) in [(false, off), (true, off), (true, marks), (true, calls)].into_iter().enumerate() {
        let opts = Options { polls: false, mark_bitmap, dirty_pages: 4096, slim, ..Options::default() };
        let mut m = Module::new(opts);
        for (entry, bytes) in [(0x8000_1000u64, 8u32), (0x8000_2000, 4097)] {
            let mut f = Function::new(entry);
            let b0 = f.start;
            let a = f.push(b0, Op::Get(Loc::X(0)));
            f.push(b0, Op::Mark { addr: a, bytes });
            f.terminate(b0, Term::Return);
            f.verify().unwrap();
            m.add(&f, Runs::default());
        }
        let text = m.finish();
        assert!(text.contains("@a64_dirty = external global [4112 x i8]"), "the marks and their summary: {text}");
        let harness = r#"
#include <stdint.h>
#include <string.h>
typedef struct { uint64_t x[32], pc; uint8_t nzcv[4]; int halted; uint64_t v[32][2]; uint8_t rest[864 - 784]; } Ctx;
uint8_t a64_dirty[4096 + 16];
uint8_t a64_gpu_pages[4096 / 8];
void f_80001000(Ctx *);
void f_80002000(Ctx *);
static int set(void) { int n = 0; for (int i = 0; i < 4096 + 16; i++) n += a64_dirty[i] != 0; return n; }
int main(void) {
    Ctx c;
    memset(&c, 0, sizeof c);
    memset(a64_gpu_pages, 0xff, sizeof a64_gpu_pages);   /* (with the bitmap: every page a GPU page; unread without it) */
    c.x[0] = 0x1ff010;   /* (8 bytes in page 0x1ff, group 1) */
    f_80001000(&c);
    if (!(a64_dirty[0x1ff] && a64_dirty[4096 + 1] && set() == 2)) return 1;
    memset(a64_dirty, 0, sizeof a64_dirty);
    c.x[0] = 0x1ff800;   /* (4 KB and a byte, the longest mark of two pages: page 0x1ff, group 1, and 0x200, group 2's first) */
    f_80002000(&c);
    if (!(a64_dirty[0x1ff] && a64_dirty[0x200] && a64_dirty[4096 + 1] && !a64_dirty[4096 + 2] && set() == 3)) return 2;
    memset(a64_dirty, 0, sizeof a64_dirty);
    c.x[0] = 0xfff010;   /* (page 0xfff, the last: group 15's byte, the summary's last) */
    f_80001000(&c);
    if (!(a64_dirty[0xfff] && a64_dirty[4096 + 15] && set() == 2)) return 3;
#if BITMAP
    /* (the bitmap's gate: a mark of 0x1ff and 0x200 with one of them the GPU's marks both and the first page's group;
       with neither, nothing. Setting a page sets the one before it too, as host/mark_bitmap.c does, without which the
       smaller marks would leave out the mark that ends on 0x200) */
    for (int only = 0; only < 3; only++) {
        memset(a64_dirty, 0, sizeof a64_dirty);
        memset(a64_gpu_pages, 0, sizeof a64_gpu_pages);
        if (only < 2) {
            const int page = only == 0 ? 0x1ff : 0x200;
            for (int p = page - SLIM; p <= page; p++) a64_gpu_pages[p >> 3] |= (uint8_t)(1u << (p & 7));
        }
        c.x[0] = 0x1ff800;
        f_80002000(&c);
        if (only < 2 ? !(a64_dirty[0x1ff] && a64_dirty[0x200] && a64_dirty[4096 + 1] && set() == 3) : set() != 0) return 4 + only;
    }
#endif
    return 0;
}
"#;
        let dir = std::env::temp_dir().join(format!("longshot-builder-llvm-summary-{}-{n}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("f.ll"), &text).unwrap();
        std::fs::write(dir.join("h.c"), harness).unwrap();
        let exe = dir.join("t");
        let built = std::process::Command::new(clang)
            .args(["-O1", "-Wno-override-module", "-mcx16", if mark_bitmap { "-DBITMAP=1" } else { "-DBITMAP=0" }])
            .arg(if slim == off { "-DSLIM=0" } else { "-DSLIM=1" })
            .arg(dir.join("h.c"))
            .arg(dir.join("f.ll"))
            .arg("-o")
            .arg(&exe)
            .output()
            .unwrap();
        let ran = built.status.success().then(|| std::process::Command::new(&exe).status().unwrap());
        let _ = std::fs::remove_dir_all(&dir);
        assert!(built.status.success(), "{}", String::from_utf8_lossy(&built.stderr));
        assert_eq!(
            ran.and_then(|s| s.code()),
            Some(0),
            "the marks, then the first page's group's byte, bitmap {mark_bitmap}, {slim:?} (exit code: which case)"
        );
        // (the order, which the bytes at the end do not show: in each function, or in the marks' one helper)
        match text.split_once("@lifter.mark(i64 %a, i64 %last)") {
            Some((_, helper)) => summary_stored_last(&format!("define {helper}"), 4096),
            None => summary_stored_last(&text, 4096),
        }
    }
}

#[test]
fn a_thread_local_global_is_asked_for_at_each_access() {
    // (two reads with a call between, where the fiber may move to another host thread: two asks of the accessor,
    // which LLVM cannot see into)
    let mut f = Function::new(0x8000_1000);
    let b0 = f.start;
    let g = mir::Global::thread_local("hos_tls_thing");
    f.push(b0, Op::HostLoad { global: g.clone(), ty: Type::I32 });
    f.push(b0, Op::Call { target: 0x8000_2000 });
    f.push(b0, Op::HostLoad { global: g, ty: Type::I32 });
    f.terminate(b0, Term::Return);
    f.verify().unwrap();
    let mut m = Module::new(Options::default());
    m.add(&f, Runs::default());
    let text = m.finish();
    assert_eq!(text.matches("= call ptr @tls.hos_tls_thing()").count(), 2, "{text}");
    assert!(text.contains("define weak hidden ptr @tls.hos_tls_thing() noinline"), "{text}");
    let body = &text[text.find("define void @f_80001000").unwrap()..];
    assert!(!body[..body.find("\n}").unwrap()].contains("llvm.threadlocal.address"), "{text}");
    compiles(&text);
}

#[test]
fn a_host_global_s_atomics_keep_their_orderings() {
    // (a table rule's reader count and its pointer: the add and the load sequentially consistent, the first look
    // relaxed, the leave a release, each volatile as the C's objects were)
    use mir::{Order, Rmw};
    let mut f = Function::new(0x8000_1000);
    let b0 = f.start;
    let (table, readers) = (mir::Global::new("hos_t_table"), mir::Global::new("hos_table_readers_t"));
    f.push(b0, Op::HostAtomicLoad { global: table.clone(), ty: Type::I64, order: Order::Relaxed });
    let one = f.push(b0, Op::Const { ty: Type::I32, value: 1 });
    f.push(b0, Op::HostRmw { global: readers.clone(), op: Rmw::Add, value: one, order: Order::SeqCst });
    f.push(b0, Op::HostAtomicLoad { global: table, ty: Type::I64, order: Order::SeqCst });
    let minus = f.push(b0, Op::Const { ty: Type::I32, value: 0xffff_ffff });
    f.push(b0, Op::HostRmw { global: readers, op: Rmw::Add, value: minus, order: Order::Release });
    f.terminate(b0, Term::Return);
    f.verify().unwrap();
    let mut m = Module::new(Options::default());
    m.add(&f, Runs::default());
    let text = m.finish();
    assert!(text.contains("load atomic volatile i64, ptr @hos_t_table monotonic, align 8"), "{text}");
    assert!(text.contains("load atomic volatile i64, ptr @hos_t_table seq_cst, align 8"), "{text}");
    assert!(text.contains("atomicrmw volatile add ptr @hos_table_readers_t, i32 1 seq_cst, align 4"), "{text}");
    assert!(text.contains("atomicrmw volatile add ptr @hos_table_readers_t, i32 -1 release, align 4"), "{text}");
    assert!(text.contains("@hos_t_table = external global i64"), "{text}");
    assert!(text.contains("@hos_table_readers_t = external global i32"), "{text}");
    compiles(&text);
}

#[test]
fn a_splat_wider_than_128_bits_is_written_lane_by_lane() {
    // (SQRDMULH's form: the 4 x 32 products widened to 4 x i64, a <4 x i64> splat of its rounding 1 << 30 added and
    // shifted by a splat of 31. Every lane is the splat's value, the lanes past 128 bits too)
    use mir::{BinOp, Cast, Elem};
    let mut f = Function::new(0x8000_1000);
    let b0 = f.start;
    let (i4, l4) = (Type::Vec(4, Elem::I32), Type::Vec(4, Elem::I64));
    let v = f.push(b0, Op::Get(Loc::V(0)));
    let v = f.push(b0, Op::Bitcast(i4, v));
    let wide = f.push(b0, Op::Cast(Cast::Sext, l4, v));
    let product = f.push(b0, Op::Bin(BinOp::Mul, wide, wide));
    let round = f.push(b0, Op::Const { ty: Type::I64, value: 1 << 30 });
    let round = f.push(b0, Op::Splat(l4, round));
    let sum = f.push(b0, Op::Bin(BinOp::Add, product, round));
    let by = f.push(b0, Op::Const { ty: Type::I64, value: 31 });
    let by = f.push(b0, Op::Splat(l4, by));
    let high = f.push(b0, Op::Bin(BinOp::AShr, sum, by));
    let narrow = f.push(b0, Op::Cast(Cast::Trunc, i4, high));
    let back = f.push(b0, Op::Bitcast(mir::V128, narrow));
    f.push(b0, Op::Set(Loc::V(0), back));
    f.terminate(b0, Term::Return);
    f.verify().unwrap();
    let mut m = Module::new(Options::default());
    m.add(&f, Runs::default());
    let text = m.finish();
    assert!(text.contains("<i64 1073741824, i64 1073741824, i64 1073741824, i64 1073741824>"), "{text}");
    assert!(text.contains("<i64 31, i64 31, i64 31, i64 31>"), "{text}");
    compiles(&text);
}

#[test]
fn a_nan_constant_is_defined_with_its_payload() {
    // (a float NaN with a payload, a bitcast of an integer constant, and a splat of it: each defined, the payload kept)
    let mut f = Function::new(0x8000_1000);
    let b0 = f.start;
    let int = f.push(b0, Op::Const { ty: Type::I32, value: 0x7fc0_1234 });
    let nan = f.push(b0, Op::Bitcast(Type::F32, int));
    let lanes = f.push(b0, Op::Splat(Type::Vec(4, mir::Elem::F32), nan));
    let v = f.push(b0, Op::Bitcast(mir::V128, lanes));
    f.push(b0, Op::Set(Loc::V(0), v));
    let back = f.push(b0, Op::Bitcast(Type::I32, nan));
    let wide = f.push(b0, Op::Cast(mir::Cast::Zext, Type::I64, back));
    f.push(b0, Op::Set(Loc::X(0), wide));
    f.terminate(b0, Term::Return);
    f.verify().unwrap();
    let mut m = Module::new(Options::default());
    m.add(&f, Runs::default());
    let text = m.finish();
    for x in [nan, lanes] {
        assert!(text.contains(&format!("%v{} = ", x.0)), "%v{} defined: {text}", x.0);
    }
    assert!(text.contains(&format!("bitcast i32 {} to float", 0x7fc0_1234)), "{text}");
    compiles(&text);
}

#[test]
fn the_abi_is_the_runtime_s_a64_config_h() {
    // (builder/rt/a64_config.h, which the runtime is built with: the IR's fixed choices are its values)
    let h = include_str!("../../../rt/a64_config.h");
    let define = |name: &str| {
        let line = h.lines().find(|l| l.starts_with(&format!("#define {name} "))).unwrap_or_else(|| panic!("{name}"));
        let v = line.split_whitespace().nth(2).unwrap().trim_end_matches("ULL");
        match v.strip_prefix("0x") {
            Some(hex) => u64::from_str_radix(hex, 16).unwrap(),
            None => v.parse::<u64>().unwrap(),
        }
    };
    assert_eq!(define("A64_HOST_BASE"), abi::MEMORY_BASE);
    assert_eq!(define("A64_DIRTY_PAGES"), abi::DIRTY_PAGES);
    assert_eq!(define("A64_DIRTY_SUM_SHIFT"), u64::from(abi::DIRTY_SUM_SHIFT));
    assert_eq!(define("A64_MARK_BITMAP") == 1, abi::MARK_BITMAP);
    assert_eq!(define("A64_POLLING") == 1, abi::POLLS);
    assert!(Options::default().abi_differs().is_empty());
    let o = Options { polls: false, dirty_pages: 4096, ..Options::default() };
    assert_eq!(o.abi_differs(), ["polls", "the page marks' size"]);
    let o = Options { callee_saved: false, count_checks: true, ..Options::default() };
    assert!(o.abi_differs().is_empty(), "the sync and the counters are no part of the ABI");
}

/// The SSA names `line` has where `shape` has `%_`, if `line` is `shape` (each `%_` one SSA name: `%` and letters,
/// digits, `.` or `_`).
/// The loads of a byte of the GPU's page bitmap (`@a64_gpu_pages`) that the IR value `v` is computed from: its
/// definition's operands followed back to such loads.
fn bitmap_loads(lines: &[&str], v: &str) -> Vec<String> {
    let (mut found, mut todo, mut seen) = (Vec::new(), vec![v.to_string()], Vec::new());
    while let Some(v) = todo.pop() {
        if seen.contains(&v) {
            continue;
        }
        let Some(def) = lines.iter().find_map(|l| l.strip_prefix(&format!("{v} = "))) else {
            seen.push(v);
            continue;
        };
        if let Some(p) = shaped(def, "load atomic i8, ptr %_ unordered, align 1") {
            if table_index(lines, p[0], "@a64_gpu_pages").is_some() {
                found.push(v.clone());
            }
        } else {
            todo.extend(def.split([' ', ',']).filter(|w| w.starts_with('%')).map(str::to_string));
        }
        seen.push(v);
    }
    found
}

/// The index of the byte of the table `global` (a global of bytes) that the IR pointer `p` is defined as (a GEP of i8 or of
/// the global's own array type).
fn table_index<'a>(lines: &[&'a str], p: &str, global: &str) -> Option<&'a str> {
    let mut def = lines.iter().find_map(|l| l.strip_prefix(&format!("{p} = getelementptr ")))?;
    while let Some(rest) = ["inbounds ", "nuw ", "nusw "].iter().find_map(|f| def.strip_prefix(f)) {
        def = rest;
    }
    let rest = def.strip_prefix(&format!("i8, ptr {global}, i64 ")).or_else(|| {
        let (_, rest) = def.strip_prefix('[')?.split_once(" x i8], ptr ")?;
        let (zero, rest) = rest.strip_prefix(&format!("{global}, "))?.split_once(", i64 ")?;
        let (ty, zero) = zero.split_once(' ')?;
        (ty.starts_with('i') && zero == "0").then_some(rest)
    })?;
    (!rest.contains(' ')).then_some(rest)
}

/// The stores into the dirty-page table (`@a64_dirty`) that are not a release store of a byte (a mark without its
/// ordering).
fn plain_marks<'a>(lines: &[&'a str]) -> Vec<&'a str> {
    let into = |l: &str| {
        let p =
            l.strip_prefix("store ").and_then(|r| r.split(", ptr ").nth(1)).and_then(|r| r.split([',', ' ']).next());
        p.is_some_and(|p| p == "@a64_dirty" || table_index(lines, p, "@a64_dirty").is_some())
    };
    let release = |l: &str| shaped(l, "store atomic i8 1, ptr %_ release, align 1").is_some();
    lines.iter().copied().filter(|&l| into(l) && !release(l)).collect()
}

/// Whether a branch's condition `cond` is an `or` of two values, each computed from its own byte of the GPU's page
/// bitmap (and none from another).
fn either_bit(lines: &[&str], cond: &str) -> bool {
    let Some(bits) = shaped(cond, "or i1 %_, %_") else { return false };
    let (a, b) = (bitmap_loads(lines, bits[0]), bitmap_loads(lines, bits[1]));
    bits[0] != bits[1] && a.len() == 1 && b.len() == 1 && a != b
}

/// The line that defines `name` (`name = ...`), or "".
fn def_of<'a>(lines: &[&'a str], name: &str) -> &'a str {
    lines.iter().copied().find(|l| l.strip_prefix(name).is_some_and(|r| r.starts_with(" = "))).unwrap_or("")
}

/// The page a summary byte's index answers for (rt/a64.h A64_DIRTY_SUM: the marks' size plus the page's group), or None
/// where `index` is not a summary byte's.
fn summary_page<'a>(lines: &[&'a str], index: &str) -> Option<&'a str> {
    let group = shaped(def_of(lines, index), &format!("%_ = add i64 %_, {}", Options::default().dirty_pages))?[1];
    Some(shaped(def_of(lines, group), &format!("%_ = lshr i64 %_, {}", abi::DIRTY_SUM_SHIFT))?[1])
}

/// Of a `width`-byte mark at `addr`'s two page indices, its first byte's: the one whose address is `addr` itself, the
/// other's `addr` plus `width - 1` (a page index is `and i64 (lshr i64 <address>, 12), <pages - 1>`).
fn first_page<'a>(lines: &[&'a str], a: &'a str, b: &'a str, width: u64, addr: &str) -> Option<&'a str> {
    let mask = Options::default().dirty_pages - 1;
    let address = |p: &str| {
        let x = shaped(def_of(lines, p), &format!("%_ = and i64 %_, {mask}"))?[1];
        Some(shaped(def_of(lines, x), "%_ = lshr i64 %_, 12")?[1])
    };
    let (at_a, at_b) = (address(a)?, address(b)?);
    let adds = |last: &str| shaped(def_of(lines, last), &format!("%_ = add i64 {addr}, {}", width - 1)).is_some();
    if at_a == addr && adds(at_b) {
        Some(a)
    } else if at_b == addr && adds(at_a) {
        Some(b)
    } else {
        None
    }
}

fn shaped<'a>(line: &'a str, shape: &str) -> Option<Vec<&'a str>> {
    let mut names = Vec::new();
    let mut rest = line;
    for (i, piece) in shape.split("%_").enumerate() {
        if i > 0 {
            let n = rest.strip_prefix('%')?.find(|c: char| !(c.is_ascii_alphanumeric() || c == '.' || c == '_'));
            let n = 1 + n.unwrap_or(rest.len() - 1);
            if n == 1 {
                return None;
            }
            names.push(&rest[..n]);
            rest = &rest[n..];
        }
        rest = rest.strip_prefix(piece)?;
    }
    rest.is_empty().then_some(names)
}

#[test]
fn each_ordered_op_is_written_with_its_ordering() {
    // (#1507: the writer's half of sem's each_memory_ordering_class_lowers_with_its_ordering: what each ordered op
    // becomes in LLVM's IR, whose atomics and fences LLVM then compiles for the host. At each width, an ordered load or
    // store stays atomic with its ordering, each RMW and a compare-exchange (CASP's 128 bits too) sequentially
    // consistent; a barrier is a seq_cst fence, an exclusive a call to the runtime's monitor (declared with no
    // attribute that would let LLVM drop it) with its size, a store's page mark release stores into the dirty-page
    // table, where the GPU's page bitmap says the page is mapped. Each is one line of exactly its shape (no syncscope, no
    // other ordering), in the ops' order and, but for the mark's stores, in the entry block (no branch to skip one), the
    // op's own value its result, its pointer the guest address's; guest memory is the writer's own window, reached only
    // at the access's address, and no other line names an atomic, a fence or the monitor, or touches guest memory)
    use mir::{Cast, Order, Rmw};

    /// What follows an op's line: a compare-exchange's value, LDXP's two halves.
    enum After {
        Nothing,
        Value(String, &'static str),
        Halves,
    }
    let mut f = Function::new(0x8000_1000);
    let b = f.start;
    let at = f.push(b, Op::Get(Loc::X(1)));
    let v = f.push(b, Op::Get(Loc::X(2)));
    let w = f.push(b, Op::Get(Loc::X(3)));
    let n = |v: mir::Value| format!("%v{}", v.0);
    let mut wants: Vec<(String, After)> = Vec::new();
    for (ty, t) in [(Type::I8, "i8"), (Type::I16, "i16"), (Type::I32, "i32"), (Type::I64, "i64")] {
        let narrow = |f: &mut Function, v| if ty == Type::I64 { v } else { f.push(b, Op::Cast(Cast::Trunc, ty, v)) };
        let (x, y) = (narrow(&mut f, v), narrow(&mut f, w));
        let align = ty.bits() / 8;
        for (order, o) in [(Order::SeqCst, "seq_cst"), (Order::Acquire, "acquire")] {
            let l = f.push(b, Op::Load { ty, addr: at, order: Some(order) });
            wants.push((format!("{} = load atomic {t}, ptr %_ {o}, align {align}", n(l)), After::Nothing));
        }
        f.push(b, Op::Store { addr: at, value: x, space: Space::Guest, order: Some(Order::SeqCst) });
        wants.push((format!("store atomic {t} {}, ptr %_ seq_cst, align {align}", n(x)), After::Nothing));
        for (op, name) in [
            (Rmw::Add, "add"),
            (Rmw::And, "and"),
            (Rmw::Xor, "xor"),
            (Rmw::Or, "or"),
            (Rmw::Max, "max"),
            (Rmw::Min, "min"),
            (Rmw::UMax, "umax"),
            (Rmw::UMin, "umin"),
            (Rmw::Xchg, "xchg"),
        ] {
            let r = f.push(b, Op::AtomicRmw { op, addr: at, value: x, order: Order::SeqCst });
            let shape = format!("{} = atomicrmw {name} ptr %_, {t} {} seq_cst, align {align}", n(r), n(x));
            wants.push((shape, After::Nothing));
        }
        let c = f.push(b, Op::CmpXchg { addr: at, expected: x, new: y });
        let shape = format!("%_ = cmpxchg ptr %_, {t} {}, {t} {} seq_cst seq_cst, align {align}", n(x), n(y));
        wants.push((shape, After::Value(n(c), t)));
    }
    let (wx, wy) = (f.push(b, Op::Cast(Cast::Zext, Type::I128, v)), f.push(b, Op::Cast(Cast::Zext, Type::I128, w)));
    let c = f.push(b, Op::CmpXchg { addr: at, expected: wx, new: wy });
    let shape = format!("%_ = cmpxchg ptr %_, i128 {}, i128 {} seq_cst seq_cst, align 16", n(wx), n(wy));
    wants.push((shape, After::Value(n(c), "i128")));
    f.push(b, Op::Fence);
    wants.push(("fence seq_cst".to_string(), After::Nothing));
    let (a, x, y) = (n(at), n(v), n(w));
    for bytes in [1, 2, 4, 8] {
        let l = f.push(b, Op::Ldxr { addr: at, bytes });
        wants.push((format!("{} = call i64 @recomp_ldxr(ptr %c, i64 {a}, i32 {bytes})", n(l)), After::Nothing));
        let s = f.push(b, Op::Stxr { addr: at, bytes, value: v });
        let shape = format!("{} = call i32 @recomp_stxr(ptr %c, i64 {a}, i32 {bytes}, i64 {x})", n(s));
        wants.push((shape, After::Nothing));
    }
    for bytes in [4, 8] {
        f.push(b, Op::Ldxp { addr: at, bytes });
        let shape = format!("call void @recomp_ldxp(ptr %c, i64 {a}, i32 {bytes}, ptr %x.lo, ptr %x.hi)");
        wants.push((shape, After::Halves));
        let s = f.push(b, Op::Stxp { addr: at, bytes, lo: v, hi: w });
        let shape = format!("{} = call i32 @recomp_stxp(ptr %c, i64 {a}, i32 {bytes}, i64 {x}, i64 {y})", n(s));
        wants.push((shape, After::Nothing));
    }
    // (last: a mark may branch, on the GPU's pages)
    f.push(b, Op::Mark { addr: at, bytes: 8 });
    let marks = 3; // (a mark's two pages' stores, then its group's summary byte's: rt/a64.h A64_DIRTY_SUM)
    f.terminate(b, Term::Return);
    f.verify().unwrap();
    let opts = Options::default();
    let window = format!("%mem = inttoptr i64 {} to ptr", opts.memory_base);
    let mut m = Module::new(opts);
    m.add(&f, Runs::default());
    let text = m.finish();
    // (comments and attached metadata dropped: a line is what LLVM reads of it, its ordering and its operands)
    let lines: Vec<&str> =
        text.lines().map(|l| l.split(';').next().unwrap_or("").split(", !").next().unwrap_or("").trim()).collect();
    fn words(l: &str) -> Vec<&str> {
        l.split([' ', ',', '(', ')']).filter(|w| !w.is_empty()).collect()
    }
    assert_eq!(lines.iter().filter(|l| l.starts_with("%mem = ")).collect::<Vec<_>>(), [&window], "{text}");
    // guest memory's base is used only for the access's address: its pointers
    let mut guest = Vec::new();
    for l in &lines {
        if !l.starts_with("%mem = ") && words(l).contains(&"%mem") {
            let names = shaped(l, &format!("%_ = getelementptr i8, ptr %mem, i64 {a}"));
            guest.push(names.unwrap_or_else(|| panic!("{l:?}: guest memory not at the address:\n{text}"))[0]);
        }
    }
    let touches = |l: &str| !l.contains("getelementptr i8, ptr %mem,") && words(l).iter().any(|w| guest.contains(w));
    let named: Vec<usize> = (0..lines.len())
        .filter(|&i| {
            let l = lines[i];
            // (the marks' unordered loads of the GPU page bitmap are not the guest's accesses; any access through a
            // guest pointer is)
            !l.starts_with("declare ")
                && (touches(l)
                    || (!l.contains(" unordered")
                        && ["atomic", "cmpxchg", "fence", "@recomp_"].iter().any(|w| l.contains(w))))
        })
        .collect();
    let wanted = wants.len() + marks;
    assert_eq!(named.len(), wanted, "{:#?}\n{text}", named.iter().map(|&i| lines[i]).collect::<Vec<_>>());
    for (&i, (shape, after)) in named.iter().zip(&wants) {
        let names = shaped(lines[i], shape).unwrap_or_else(|| panic!("{:?} is not {shape:?}:\n{text}", lines[i]));
        if shape.contains("ptr %_") {
            assert!(guest.contains(names.last().unwrap()), "{:?}: not a guest pointer:\n{text}", lines[i]);
        }
        match after {
            After::Nothing => {}
            After::Value(value, ty) => {
                let want = format!("{value} = extractvalue {{ {ty}, i1 }} {}, 0", names[0]);
                assert_eq!(lines[i + 1], want, "{text}");
            }
            After::Halves => {
                let ok = shaped(lines[i + 1], "%_ = load i64, ptr %x.lo").is_some()
                    && shaped(lines[i + 2], "%_ = load i64, ptr %x.hi").is_some();
                assert!(ok, "{:?}: its halves\n{text}", lines[i]);
            }
        }
    }
    // the ops in the entry block, none skipped by a branch, and the function entered there: its prologue ends in a
    // jump to it and branches nowhere else
    let entry = lines.iter().position(|l| *l == "b0:").expect("the entry block");
    let define = lines[..entry].iter().rposition(|l| l.starts_with("define ")).expect("the function");
    assert_eq!(lines[entry - 1], "br label %b0", "{text}");
    let body = define + 1 + usize::from(lines[define + 1] == "entry:");
    for l in &lines[body..entry - 1] {
        let ends = ["br ", "switch ", "indirectbr ", "ret", "unreachable", "resume ", "callbr "];
        assert!(!l.ends_with(':') && !ends.iter().any(|e| l.starts_with(e)), "{l:?} in the prologue:\n{text}");
    }
    let last = named[wants.len() - 1];
    for l in &lines[entry + 1..=last] {
        assert!(!l.ends_with(':') && !l.starts_with("br ") && !l.starts_with("ret"), "{l:?} in the ops:\n{text}");
    }
    // and the mark: release stores of a byte into the dirty-page table, after the ops, in the block the bitmap's branch
    // takes when a page is the GPU's
    let mut pages = Vec::new();
    for &i in &named[wants.len()..] {
        let p = shaped(lines[i], "store atomic i8 1, ptr %_ release, align 1")
            .unwrap_or_else(|| panic!("{:?} is not a mark:\n{text}", lines[i]))[0];
        let page = table_index(&lines, p, "@a64_dirty");
        pages.push(page.unwrap_or_else(|| panic!("{p}: not into the dirty-page table:\n{text}")));
    }
    assert_eq!(plain_marks(&lines), Vec::<&str>::new(), "{text}");
    // (its first byte's page and its last's: two page indices; then the marks' summary's byte, the first page's group's,
    // past the marks (rt/a64.h A64_DIRTY_SUM), after both)
    let (sums, marked): (Vec<usize>, Vec<usize>) =
        (0..pages.len()).partition(|&k| summary_page(&lines, pages[k]).is_some());
    assert!(marked.len() == 2 && sums.len() == 1, "{pages:?}: not two pages and their summary:\n{text}");
    let first = first_page(&lines, pages[marked[0]], pages[marked[1]], 8, &n(at));
    assert!(first.is_some(), "{pages:?}: not a mark's first page and its last:\n{text}");
    assert_eq!(summary_page(&lines, pages[sums[0]]), first, "not the summary byte of the first page's group:\n{text}");
    assert!(sums[0] > marked[1], "the summary's byte before a page's mark:\n{text}");
    assert!(Options::default().mark_bitmap, "the bitmap's branch is checked below");
    let branch =
        (last..named[wants.len()]).find_map(|i| shaped(lines[i], "br i1 %_, label %_, label %_").map(|n| (i, n)));
    let (i, names) = branch.unwrap_or_else(|| panic!("no bitmap branch before the mark:\n{text}"));
    // (taken when either end's page is the GPU's)
    let cond = lines.iter().find_map(|l| l.strip_prefix(&format!("{} = ", names[0]))).expect("the branch's condition");
    assert!(
        either_bit(&lines, cond),
        "{cond:?}: not either of two bits, each its own byte's of @a64_gpu_pages:\n{text}"
    );
    // (the bits the GPU's page bitmap's, not the dirty-page table's)
    let bitmap = lines[last + 1..i].iter().filter(|l| l.contains("@a64_gpu_pages")).count();
    let dirty = lines[last + 1..i].iter().any(|l| l.contains("@a64_dirty"));
    assert!(bitmap == 2 && !dirty, "the bits not read from @a64_gpu_pages:\n{text}");
    assert_eq!(lines[i + 1], format!("{}:", &names[1][1..]), "the mapped page's block after the branch:\n{text}");
    let done = format!("{}:", &names[2][1..]);
    let end = lines.iter().position(|l| *l == done).unwrap_or_else(|| panic!("no {done}:\n{text}"));
    for &m in &named[wants.len()..] {
        let between = &lines[i + 2..m];
        assert!(
            m < end && !between.iter().any(|l| l.ends_with(':') || l.starts_with("br ")),
            "{:?}:\n{text}",
            lines[m]
        );
    }
    // the monitor's declarations and the lifted function: no function attribute that would let LLVM assume a call
    // touches less memory than all of it or never synchronizes (and so drop it, or move a guest access across it), nor
    // an attribute group that could hold one (memory(readwrite) is LLVM's default; willreturn alone drops nothing;
    // a parameter's own attributes are about that pointer alone)
    fn function_attrs<'a>(line: &'a str, lines: &[&'a str]) -> Vec<String> {
        let open = line.find('(').expect("a parameter list");
        let mut depth = 0;
        let close = open
            + line[open..]
                .find(|c| {
                    depth += match c {
                        '(' => 1,
                        ')' => -1,
                        _ => 0,
                    };
                    depth == 0
                })
                .expect("its end");
        let own = line[close + 1..].trim_end_matches('{').to_string();
        let mut attrs = vec![own.replace("memory(readwrite)", "")];
        for g in own.split_whitespace().filter(|w| w.starts_with('#')) {
            let group = lines.iter().find_map(|l| l.strip_prefix(&format!("attributes {g} = ")));
            attrs.push(group.unwrap_or_else(|| panic!("no attributes {g}")).replace("memory(readwrite)", ""));
        }
        attrs
    }
    let lax = ["memory(", "readnone", "readonly", "writeonly", "argmemonly", "inaccessible", "nosync", "speculatable"];
    for name in ["recomp_ldxr", "recomp_stxr", "recomp_ldxp", "recomp_stxp"] {
        let declared: Vec<&&str> =
            lines.iter().filter(|l| l.contains(&format!("@{name}(")) && l.starts_with("declare")).collect();
        assert_eq!(declared.len(), 1, "{name}:\n{text}");
        let attrs = function_attrs(declared[0], &lines);
        let ok = !attrs.iter().any(|a| lax.iter().any(|l| a.contains(l)));
        assert!(ok, "{:?}:\n{text}", declared[0]);
    }
    let attrs = function_attrs(lines[define], &lines);
    assert!(!attrs.iter().any(|a| lax.iter().any(|l| a.contains(l))), "{attrs:?}:\n{text}");
    compiles(&text);
    // and a mark before a barrier after it: written before the fence (one set after it could be seen after bytes
    // another thread reads past the barrier); marks of each width an access has (a byte's, STLRB's, to STP Q's 32 and DC
    // ZVA's 64) and some a shared mark has (to a page and a byte, the widest mir::verify lets through), each its own branch and release stores; in a function
    // that ran and in a cold one, with the same attributes' check
    for cold in [false, true] {
        let mut f = Function::new(0x8000_2000);
        let b = f.start;
        let at = f.push(b, Op::Get(Loc::X(1)));
        let widths = [1, 2, 4, 8, 16, 32, 40, 64, 4096, 4097];
        for bytes in widths {
            f.push(b, Op::Mark { addr: at, bytes });
        }
        f.push(b, Op::Fence);
        f.terminate(b, Term::Return);
        f.verify().unwrap();
        let mut m = Module::new(Options::default());
        m.add(&f, Runs { cold, ..Runs::default() });
        let text = m.finish();
        let lines: Vec<&str> =
            text.lines().map(|l| l.split(';').next().unwrap_or("").split(", !").next().unwrap_or("").trim()).collect();
        let define = lines.iter().position(|l| l.starts_with("define ")).expect("the function");
        let attrs = function_attrs(lines[define], &lines);
        assert!(!attrs.iter().any(|a| lax.iter().any(|l| a.contains(l))), "{attrs:?}:\n{text}");
        let fence = lines.iter().position(|l| *l == "fence seq_cst").unwrap_or_else(|| panic!("no fence:\n{text}"));
        assert_eq!(plain_marks(&lines), Vec::<&str>::new(), "{text}");
        let marks: Vec<usize> = (0..lines.len()).filter(|&i| lines[i].starts_with("store atomic ")).collect();
        let release = marks.iter().all(|&i| shaped(lines[i], "store atomic i8 1, ptr %_ release, align 1").is_some());
        let ok = release && marks.len() > widths.len();
        assert!(ok, "the marks not release stores of a byte, one at least each:\n{text}");
        assert!(marks.iter().all(|&i| i < fence), "the marks after the fence:\n{text}");
        // (each mark's branch on the GPU's page bitmap, the byte's too: taken when either of two bits read from
        // @a64_gpu_pages is set, to the block of its marks, which jumps to where both edges meet; the fence after the
        // last of those)
        let entry = lines.iter().position(|l| *l == "b0:").expect("the entry block");
        let (mut from, mut in_blocks, mut last_join, mut branches) = (entry, 0, 0, 0);
        for k in entry..fence {
            let Some(br) = shaped(lines[k], "br i1 %_, label %_, label %_") else { continue };
            let cond = lines.iter().find_map(|l| l.strip_prefix(&format!("{} = ", br[0]))).expect("its condition");
            let window = &lines[from..k];
            let bitmap = window.iter().filter(|l| l.contains("@a64_gpu_pages")).count();
            let ok = either_bit(&lines, cond) && bitmap == 2 && !window.iter().any(|l| l.contains("@a64_dirty"));
            assert!(ok, "{cond:?}: not either of two bits of @a64_gpu_pages:\n{text}");
            assert_eq!(lines[k + 1], format!("{}:", &br[1][1..]), "the mapped page's block after the branch:\n{text}");
            let done = format!("{}:", &br[2][1..]);
            let join = lines.iter().position(|l| *l == done).unwrap_or_else(|| panic!("no {done}:\n{text}"));
            assert_eq!(lines[join - 1], format!("br label {}", br[2]), "{text}");
            // (the mapped page's block: its marks, then the jump to the join, and nothing that leaves it another way)
            let block = &lines[k + 2..join - 1];
            let left = block
                .iter()
                .any(|l| l.ends_with(':') || ["br ", "ret", "unreachable", "switch "].iter().any(|e| l.starts_with(e)));
            assert!(!left, "the mapped page's block leaves before the join:\n{text}");
            let n = block.iter().filter(|l| l.starts_with("store atomic ")).count();
            assert!(n >= 1, "a mapped page's block without its marks:\n{text}");
            // (a mark wider than a byte may cross a page: its first byte's page and its last's, two indices)
            let into: Vec<Option<&str>> = block
                .iter()
                .filter_map(|l| shaped(l, "store atomic i8 1, ptr %_ release, align 1"))
                .map(|p| table_index(&lines, p[0], "@a64_dirty"))
                .collect();
            let ok = into.len() == n && into.iter().all(Option::is_some);
            assert!(ok, "a mark's store not into @a64_dirty:\n{text}");
            // (and the summary's byte, the first page's group's, after both: one more store, not a page)
            let width = widths[branches];
            let indices: Vec<&str> = into.into_iter().flatten().collect();
            let (sums, mut pages): (Vec<&str>, Vec<&str>) =
                indices.iter().partition(|i| summary_page(&lines, i).is_some());
            let addr = format!("%v{}", at.0);
            let first =
                (pages.len() == 2).then(|| first_page(&lines, pages[0], pages[1], width as u64, &addr)).flatten();
            assert!(first.is_some(), "a {width}-byte mark without its first page and its last:\n{text}");
            let sum_last = indices.last().is_some_and(|i| sums.contains(i));
            // (one group's byte answers for a mark of two pages at most, 4 KB and a byte: every width here is one)
            assert!(
                sums.len() == 1 && summary_page(&lines, sums[0]) == first && sum_last,
                "a {width}-byte mark without its first page's summary byte after its pages:\n{text}"
            );
            pages.sort_unstable();
            pages.dedup();
            assert!(pages.len() == 2, "a {width}-byte mark of one page:\n{text}");
            (in_blocks, from, last_join, branches) = (in_blocks + n, join, join, branches + 1);
        }
        assert_eq!(branches, widths.len(), "a mark without its branch (and its stores):\n{text}");
        assert_eq!(in_blocks, marks.len(), "a mark outside its mapped page's block:\n{text}");
        assert!(last_join > 0 && last_join < fence, "the fence before the marks' join:\n{text}");
        compiles(&text);
    }
    // and a mark before an ordered access of any kind (not a fence alone): its stores, and its join, before it; and a
    // write's own mark (an ordered store's, an RMW's, a compare-exchange's, a plain store's) after it; each after an
    // ordered load of another address, the access at its own
    for (k, after) in (0..10).map(|k| (k, false)).chain([2, 3, 4, 10].map(|k| (k, true))) {
        let mut f = Function::new(0x8000_3000);
        let b = f.start;
        let at = f.push(b, Op::Get(Loc::X(1)));
        let v = f.push(b, Op::Get(Loc::X(2)));
        let other = f.push(b, Op::Get(Loc::X(3)));
        f.push(b, Op::Load { ty: Type::I64, addr: other, order: Some(Order::SeqCst) });
        let (op, access) = match k {
            0 => (Op::Load { ty: Type::I64, addr: at, order: Some(Order::SeqCst) }, "load atomic i64"),
            1 => (Op::Load { ty: Type::I64, addr: at, order: Some(Order::Acquire) }, "load atomic i64"),
            2 => {
                (Op::Store { addr: at, value: v, space: Space::Guest, order: Some(Order::SeqCst) }, "store atomic i64")
            }
            3 => (Op::AtomicRmw { op: Rmw::Add, addr: at, value: v, order: Order::SeqCst }, "atomicrmw add"),
            4 => (Op::CmpXchg { addr: at, expected: v, new: v }, "cmpxchg ptr"),
            5 => (Op::Ldxr { addr: at, bytes: 8 }, "call i64 @recomp_ldxr("),
            6 => (Op::Stxr { addr: at, bytes: 8, value: v }, "call i32 @recomp_stxr("),
            7 => (Op::Ldxp { addr: at, bytes: 8 }, "call void @recomp_ldxp("),
            8 => (Op::Stxp { addr: at, bytes: 8, lo: v, hi: v }, "call i32 @recomp_stxp("),
            9 => (Op::Fence, "fence seq_cst"),
            _ => (Op::Store { addr: at, value: v, space: Space::Guest, order: None }, "store i64"),
        };
        if after {
            f.push(b, op);
            f.push(b, Op::Mark { addr: at, bytes: 8 });
        } else {
            f.push(b, Op::Mark { addr: at, bytes: 8 });
            f.push(b, op);
        }
        f.terminate(b, Term::Return);
        f.verify().unwrap();
        let mut m = Module::new(Options::default());
        m.add(&f, Runs::default());
        let text = m.finish();
        let lines: Vec<&str> =
            text.lines().map(|l| l.split(';').next().unwrap_or("").split(", !").next().unwrap_or("").trim()).collect();
        let a = format!("%v{}", at.0);
        let at = lines.iter().rposition(|l| l.contains(access)).unwrap_or_else(|| panic!("no {access}:\n{text}"));
        // (its address: a GEP of the window at the access's own, or the monitor's argument)
        let own = match lines[at].split_once("ptr %") {
            _ if k == 9 => true,
            _ if (5..9).contains(&k) => lines[at].contains(&format!("(ptr %c, i64 {a}, ")),
            Some((_, p)) => {
                let p = format!("%{}", &p[..p.find([' ', ',']).unwrap_or(p.len())]);
                lines.contains(&format!("{p} = getelementptr i8, ptr %mem, i64 {a}").as_str())
            }
            None => false,
        };
        assert!(own, "the {access} not at its own address:\n{text}");
        let marks: Vec<usize> = (0..lines.len()).filter(|&i| lines[i].starts_with("store atomic i8 1, ptr ")).collect();
        let br =
            marks.first().and_then(|&m| (0..m).rev().find_map(|i| shaped(lines[i], "br i1 %_, label %_, label %_")));
        let br = br.unwrap_or_else(|| panic!("no mark under a bitmap branch:\n{text}"));
        let done = format!("{}:", &br[2][1..]);
        let join = lines.iter().position(|l| *l == done).unwrap_or_else(|| panic!("no {done}:\n{text}"));
        let branch = lines.iter().position(|l| l.starts_with(&format!("br i1 {},", br[0]))).expect("the branch");
        if after {
            assert!(marks.iter().all(|&i| i > at) && branch > at, "the {access}'s mark before it:\n{text}");
        } else {
            assert!(marks.iter().all(|&i| i < at), "the mark after its {access}:\n{text}");
            assert!(join < at, "the {access} before the mark's join:\n{text}");
        }
        compiles(&text);
    }
}

/// A function of `blocks` blocks (their edges, reads, writes and calls drawn from `seed`) for the sync's checks.
fn drawn(seed: u64, blocks: u32) -> Function {
    let mut state = seed.wrapping_mul(0x9e37_79b9_7f4a_7c15) | 1;
    let mut draw = |n: u64| {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        (state >> 33) % n
    };
    let locs = [Loc::X(0), Loc::X(9), Loc::X(19), Loc::Sp, Loc::X(30)];
    let mut f = Function::new(0x8000_1000);
    let ids: Vec<BlockId> =
        std::iter::once(f.start).chain((1..blocks).map(|b| f.add_block(0x8000_1000 + 4 * u64::from(b)))).collect();
    if draw(4) == 0 {
        f.entries = vec![f.start, ids[draw(u64::from(blocks)) as usize]];
    }
    for &b in &ids {
        for _ in 0..draw(5) {
            let loc = locs[draw(locs.len() as u64) as usize];
            match draw(8) {
                0..=2 => {
                    f.push(b, Op::Get(loc));
                }
                3..=5 => {
                    let v = f.push(b, Op::Const { ty: Type::I64, value: 7 });
                    f.push(b, Op::Set(loc, v));
                }
                6 => {
                    f.push(b, Op::Call { target: 0x8000_2000 });
                }
                _ => {
                    f.push(b, Op::Svc { imm: 1 });
                }
            }
        }
        let mut edge = || match draw(8) {
            0 => Edge::new(Dest::Tail(0x8000_3000), false),
            _ => Edge::new(Dest::Block(ids[draw(u64::from(blocks)) as usize]), false),
        };
        let (then, otherwise) = (edge(), edge());
        let term = match draw(6) {
            0 => Term::Return,
            1 => Term::Jump(then),
            _ => Term::Branch { cond: f.push(b, Op::Const { ty: Type::I1, value: 1 }), then, otherwise },
        };
        f.terminate(b, term);
    }
    f.verify().unwrap();
    f
}

#[test]
fn the_state_is_whole_wherever_it_is_read_with_the_stores_at_the_joins_and_without() {
    let (mut edges, mut caught) = (0, 0);
    for seed in 0..4000 {
        let f = drawn(seed, 2 + (seed % 9) as u32);
        for callee_saved in [true, false] {
            let plain = sync::sync(&f, callee_saved, false, None);
            assert!(plain.edges.is_empty());
            assert_eq!(sync::check(&f, &plain, callee_saved, None), Ok(()), "{f}");
            let mut s = sync::sync(&f, callee_saved, true, None);
            assert_eq!(sync::check(&f, &s, callee_saved, None), Ok(()), "{f}");
            // (without one of them, the check finds the stale place, where a run can reach the way with it written)
            edges += s.edges.len();
            for at in s.edges.keys().copied().collect::<Vec<_>>() {
                let locs = s.edges.remove(&at).unwrap();
                caught += usize::from(sync::check(&f, &s, callee_saved, None).is_err());
                s.edges.insert(at, locs);
            }
        }
    }
    assert!(edges > 1000, "{edges} ways with stores");
    assert!(caught > 1000, "{caught} of {edges} found missing");
}

#[test]
fn a_location_written_on_one_way_into_a_join_is_stored_on_that_way_and_not_loaded_for_the_other() {
    // (x9 is written on one side of a diamond between two calls: the other side neither loads nor stores it)
    let mut f = Function::new(0x8000_1000);
    let b0 = f.start;
    let (b1, b2, b3) = (f.add_block(0x8000_1004), f.add_block(0x8000_1008), f.add_block(0x8000_100c));
    f.push(b0, Op::Call { target: 0x8000_2000 });
    let z = f.push(b0, Op::Get(Loc::Flag(Flag::Z)));
    f.terminate(
        b0,
        Term::Branch { cond: z, then: Edge::new(Dest::Block(b1), false), otherwise: Edge::new(Dest::Block(b2), false) },
    );
    let seven = f.push(b1, Op::Const { ty: Type::I64, value: 7 });
    f.push(b1, Op::Set(Loc::X(9), seven));
    f.terminate(b1, Term::Jump(Edge::new(Dest::Block(b3), false)));
    f.terminate(b2, Term::Jump(Edge::new(Dest::Block(b3), false)));
    f.push(b3, Op::Call { target: 0x8000_2000 });
    f.terminate(b3, Term::Return);
    f.verify().unwrap();
    let text = |sync: bool| {
        let mut m = Module::new(Options { slim: Slim { sync, ..Slim::default() }, ..Options::default() });
        m.add(&f, Runs::default());
        let text = m.finish();
        compiles(&text);
        text
    };
    let x9 = |text: &str| text.matches("getelementptr inbounds i8, ptr %c, i64 72\n").count();
    assert_eq!(x9(&text(false)), 2, "loaded after the first call, stored before the second");
    let slim = text(true);
    assert_eq!(x9(&slim), 1, "stored alone:\n{slim}");
    let way = slim.split("\nb1:").nth(1).unwrap().split("\nb2:").next().unwrap();
    assert!(way.contains("ptr %c, i64 72\n"), "on its way: {way}");
}

#[test]
fn the_smaller_marks_ask_for_the_first_page_alone_and_only_when_asked() {
    let text = |slim: Slim| {
        let mut m = Module::new(Options { slim, ..Options::default() });
        m.add(&sample(), Runs::default());
        let text = m.finish();
        compiles(&text);
        text
    };
    let off = text(Slim::default());
    assert!(!off.contains("lifter.mark") && !off.contains("lifter.poll") && !off.contains("preserve_"), "{off}");
    let on = text(Slim::ON);
    let (before, helpers) = on.split_once("define internal preserve_mostcc void @lifter.poll").unwrap();
    assert_eq!(before.matches("@a64_gpu_pages, i64").count(), 1, "one page's bit:\n{on}");
    assert!(!before.contains("ptr @a64_dirty, i64"), "no mark inline:\n{on}");
    assert_eq!(before.matches("call preserve_allcc void @lifter.mark(i64 ").count(), 1, "{on}");
    assert_eq!(helpers.matches("ptr @a64_dirty, i64").count(), 3, "two pages and the group:\n{on}");
    // (no helper that calls or computes keeps the vectors: LLVM clears the upper halves it gave back)
    assert_eq!(on.matches("preserve_allcc").count(), 2, "the mark's call and its definition alone:\n{on}");
    let calls = text(Slim { mark_calls: true, ..Slim::default() });
    assert!(!calls.split_once("@lifter.mark(i64 %a, i64 %last)").unwrap().0.contains("@a64_gpu_pages, i64"), "{calls}");
    // (a timing build without the bitmap has the marks as they were)
    let mut m = Module::new(Options { mark_bitmap: false, slim: Slim::ON, ..Options::default() });
    m.add(&sample(), Runs::default());
    assert!(!m.finish().contains("lifter.mark"));
}

#[test]
fn what_lives_across_a_poll_and_a_mark_keeps_its_value() {
    // (the helpers' conventions, as compiled for a CPU with 256-bit registers: general registers and whole vectors live
    // across a mark and a poll whose host function writes every register it may)
    let Some(clang) = clang() else { return };
    if !cfg!(all(target_arch = "x86_64", target_os = "linux")) {
        return;
    }
    #[cfg(target_arch = "x86_64")]
    if !std::arch::is_x86_feature_detected!("avx2") {
        return;
    }
    let mut m = Module::new(Options { slim: Slim::ON, dirty_pages: 4096, ..Options::default() });
    m.add(&sample(), Runs::default());
    let text = m.finish()
        + r#"
define <4 x i64> @across(ptr %p, i64 %a, i64 %b, i64 %c, i64 %d, <4 x i64> %x, <4 x i64> %y) #0 {
  %x1 = add <4 x i64> %x, %y
  %y1 = xor <4 x i64> %x, %y
  %e1 = add i64 %a, %b
  %e2 = xor i64 %c, %d
  %e3 = mul i64 %a, 3
  %e4 = mul i64 %b, 5
  %e5 = mul i64 %c, 7
  %e6 = mul i64 %d, 11
  %e7 = xor i64 %a, %d
  %e8 = xor i64 %b, %c
  %e9 = add i64 %a, %c
  %e10 = add i64 %b, %d
  %k1 = call i64 asm sideeffect "", "=r,0"(i64 %e1)
  %k2 = call i64 asm sideeffect "", "=r,0"(i64 %e2)
  %k3 = call i64 asm sideeffect "", "=r,0"(i64 %e3)
  %k4 = call i64 asm sideeffect "", "=r,0"(i64 %e4)
  %k5 = call i64 asm sideeffect "", "=r,0"(i64 %e5)
  %k6 = call i64 asm sideeffect "", "=r,0"(i64 %e6)
  %k7 = call i64 asm sideeffect "", "=r,0"(i64 %e7)
  %k8 = call i64 asm sideeffect "", "=r,0"(i64 %e8)
  %k9 = call i64 asm sideeffect "", "=r,0"(i64 %e9)
  %k10 = call i64 asm sideeffect "", "=r,0"(i64 %e10)
  call preserve_allcc void @lifter.mark(i64 %a, i64 7)
  call preserve_mostcc void @lifter.poll(ptr %p)
  %s1 = add i64 %k1, %k2
  %s2 = add i64 %s1, %k3
  %s3 = add i64 %s2, %k4
  %s4 = add i64 %s3, %k5
  %s5 = add i64 %s4, %k6
  %s6 = add i64 %s5, %k7
  %s7 = add i64 %s6, %k8
  %s8 = add i64 %s7, %k9
  %s = add i64 %s8, %k10
  %i = insertelement <4 x i64> zeroinitializer, i64 %s, i64 3
  %x2 = add <4 x i64> %x1, %y1
  %r = add <4 x i64> %x2, %i
  ret <4 x i64> %r
}
"#;
    let harness = r#"
#include <stdint.h>
typedef long long v4 __attribute__((vector_size(32)));
uint8_t a64_dirty[4096 + 16], a64_gpu_pages[512];
static int polls;
void a64_poll_cur(void) {
    polls++;
    __asm__ volatile("vpcmpeqd %%ymm0, %%ymm0, %%ymm0\n\tvmovdqa %%ymm0, %%ymm1\n\tvmovdqa %%ymm0, %%ymm2\n\t"
                     "vmovdqa %%ymm0, %%ymm3\n\tvmovdqa %%ymm0, %%ymm8\n\tvmovdqa %%ymm0, %%ymm15\n\t"
                     "mov $-1, %%rax\n\tmov %%rax, %%rcx\n\tmov %%rax, %%rdx\n\tmov %%rax, %%rsi\n\tmov %%rax, %%rdi\n\t"
                     "mov %%rax, %%r8\n\tmov %%rax, %%r9\n\tmov %%rax, %%r10\n\tmov %%rax, %%r11"
                     ::: "ymm0", "ymm1", "ymm2", "ymm3", "ymm8", "ymm15", "rax", "rcx", "rdx", "rsi", "rdi", "r8", "r9",
                     "r10", "r11");
}
void a64_icall_site(void *c, uint64_t t, uint64_t *s) { (void)c; (void)t; (void)s; }
void f_80002000(void *c) { (void)c; }
void f_80003000(void *c) { (void)c; }
void *a64_lookup(uint64_t a) { (void)a; return 0; }
v4 across(int *p, uint64_t a, uint64_t b, uint64_t c, uint64_t d, v4 x, v4 y);
int main(void) {
    int flag = 1;
    const v4 x = {1, 2, 3, 4}, y = {50, 60, 70, 80};
    const v4 r = across(&flag, 0x5008, 7, 9, 32, x, y);
    const uint64_t a = 0x5008, b = 7, c = 9, d = 32;
    const uint64_t s = (a + b) + (c ^ d) + a * 3 + b * 5 + c * 7 + d * 11 + (a ^ d) + (b ^ c) + (a + c) + (b + d);
    const v4 want = (x + y) + (x ^ y) + (v4){0, 0, 0, (long long)s};
    for (int i = 0; i < 4; i++)
        if (r[i] != want[i]) return 1 + i;
    return flag != 0 || polls != 1 || !a64_dirty[5] || !a64_dirty[4096] ? 9 : 0;
}
"#;
    let run = |text: &str, name: &str| {
        let dir = std::env::temp_dir().join(format!("longshot-builder-llvm-across-{}-{name}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("f.ll"), text).unwrap();
        std::fs::write(dir.join("h.c"), harness).unwrap();
        let built = std::process::Command::new(clang)
            .args(["-O2", "-march=x86-64-v3", "-Wno-override-module"])
            .arg(dir.join("h.c"))
            .arg(dir.join("f.ll"))
            .arg("-o")
            .arg(dir.join("t"))
            .output()
            .unwrap();
        let ran = built.status.success().then(|| std::process::Command::new(dir.join("t")).status().unwrap());
        let _ = std::fs::remove_dir_all(&dir);
        assert!(built.status.success(), "{}", String::from_utf8_lossy(&built.stderr));
        ran.and_then(|s| s.code())
    };
    assert_eq!(run(&text, "most"), Some(0), "(exit code: which lane, 9 the mark or the poll)");
    // (the negative control: a poll that writes the general registers its convention keeps, without saying so. It
    // saves the registers its host call may write and gives them back after, so ten values live across it: at least
    // two are in ones it leaves to the host function (rbx, rbp, r12 to r15), and the sum in the last lane comes back
    // wrong)
    let clobber = "movq $$-1, %rax\\0Amovq $$-1, %rbx\\0Amovq $$-1, %rbp\\0Amovq $$-1, %rcx\\0Amovq $$-1, %rdx\\0Amovq $$-1, %rsi\\0A\
                   movq $$-1, %rdi\\0Amovq $$-1, %r8\\0Amovq $$-1, %r9\\0Amovq $$-1, %r10\\0Amovq $$-1, %r12\\0A\
                   movq $$-1, %r13\\0Amovq $$-1, %r14\\0Amovq $$-1, %r15";
    let broken = text.replace(
        "  call void @a64_poll_cur()\n  ret void",
        &format!("  call void @a64_poll_cur()\n  call void asm sideeffect \"{clobber}\", \"\"()\n  ret void"),
    );
    assert_ne!(broken, text);
    assert_eq!(run(&broken, "broken"), Some(4), "a poll that writes the registers it keeps: lane 3 wrong");
}

#[test]
fn each_helper_is_called_by_the_convention_it_is_defined_with() {
    // (a name is defined once, by the first function that has it: a second one may have the same helper in the other
    // place, inlined in a middle path or called)
    let first = mid_sample(0x8000_1000, Type::F32, true);
    let value = first.helpers().find_map(|(_, h)| h.mid.as_ref()).unwrap().value.clone();
    let mut second = Function::new(0x8000_2000);
    let h = second.add_helper(value);
    let b = second.start;
    let fpcr = second.push(b, Op::Get(Loc::Fpcr));
    let bits = second.push(b, Op::Cast(mir::Cast::Trunc, Type::I32, fpcr));
    let x = second.push(b, Op::Bitcast(Type::F32, bits));
    let slow = second.push(b, Op::FClass(mir::FClass::NanOrSubnormal, x));
    let r = second.push(b, Op::Checked { fast: x, slow, helper: h, args: vec![x, x, fpcr] });
    let bits = second.push(b, Op::Bitcast(Type::I32, r));
    let bits = second.push(b, Op::Cast(mir::Cast::Zext, Type::I64, bits));
    second.push(b, Op::Set(Loc::X(0), bits));
    second.terminate(b, Term::Return);
    second.verify().unwrap();
    for slim in [Slim::default(), Slim::ON] {
        let mut m = Module::new(Options { slim, ..Options::default() });
        m.add(&first, Runs::default());
        m.add(&second, Runs::default());
        let text = m.finish();
        compiles(&text);
        let cc = |line: &str| line.contains("preserve_mostcc ");
        let name = |line: &str| line.split_once("@lifter.fp.").map(|(_, r)| r.split('(').next().unwrap().to_string());
        let mut defined = std::collections::BTreeMap::new();
        for l in text.lines().filter(|l| l.starts_with("define ")) {
            name(l).map(|n| defined.insert(n, cc(l)));
        }
        let calls: Vec<&str> = text.lines().filter(|l| l.contains(" = call ") && name(l).is_some()).collect();
        assert!(calls.len() >= 3 && !defined.is_empty(), "{text}");
        for l in &calls {
            assert_eq!(defined.get(&name(l).unwrap()), Some(&cc(l)), "{l}:\n{text}");
        }
        assert!(calls.iter().all(|l| cc(l) == slim.slow), "{text}");
    }
}

/// The summaries of `drawn`'s callee (0x8000_2000): it reads one of the drawn locations, drawn by `seed`.
fn drawn_summaries(seed: u64) -> sync::Summaries {
    let locs = [Loc::X(0), Loc::X(9), Loc::X(19), Loc::Sp, Loc::X(30)];
    let reads =
        locs[(seed % locs.len() as u64) as usize].bit() | if seed.is_multiple_of(3) { Loc::X(9).bit() } else { 0 };
    [(0x8000_2000, sync::Summary { reads })].into_iter().collect()
}

#[test]
fn with_summaries_the_state_is_whole_wherever_it_is_read_and_a_call_stores_less() {
    let (mut fewer, mut caught, mut cut) = (0, 0, 0);
    for seed in 0..4000 {
        let f = drawn(seed, 2 + (seed % 9) as u32);
        let sums = drawn_summaries(seed);
        for (callee_saved, at_joins) in [(true, true), (true, false), (false, true)] {
            let plain = sync::sync(&f, callee_saved, at_joins, None);
            let mut s = sync::sync(&f, callee_saved, at_joins, Some(&sums));
            assert_eq!(sync::check(&f, &s, callee_saved, Some(&sums)), Ok(()), "{f}");
            // (without the stores at the joins, each call stores what it did or less; with them, a store may move from
            // a way into a join to the call after it)
            for (v, (spill, _)) in s.around.iter().filter(|_| !at_joins) {
                assert!(spill.iter().all(|l| plain.around[v].0.contains(l)), "{f}");
                fewer += usize::from(spill.len() < plain.around[v].0.len());
            }
            // (each location a summarized call stores is one the check needs: without it, it finds a stale place)
            // (in the blocks a run can reach: the check walks those)
            let succs = f.succs();
            let mut reach: Vec<usize> = f.entries.iter().chain([&f.start]).map(|b| b.0 as usize).collect();
            let mut seen = std::collections::BTreeSet::new();
            while let Some(b) = reach.pop() {
                if seen.insert(b) {
                    reach.extend(&succs[b]);
                }
            }
            let calls: Vec<Value> = seen
                .iter()
                .flat_map(|&b| f.block(BlockId(b as u32)).insts.clone())
                .filter(|&v| matches!(f.inst(v).op, Op::Call { .. }))
                .collect();
            for v in calls {
                for i in 0..s.around[&v].0.len() {
                    let lost = s.around.get_mut(&v).unwrap().0.remove(i);
                    // (a kept register stored only for a later read of its slot is not needed by the check)
                    if !matches!(lost, Loc::X(19..=29) | Loc::Sp) || !callee_saved {
                        cut += 1;
                        caught += usize::from(sync::check(&f, &s, callee_saved, Some(&sums)).is_err());
                    }
                    s.around.get_mut(&v).unwrap().0.insert(i, lost);
                }
            }
        }
    }
    assert!(fewer > 500, "{fewer} calls stored less");
    assert!(cut > 1000 && caught * 10 >= cut * 9, "{caught} of {cut} cut stores found");
}

#[test]
fn a_summarized_call_does_not_store_a_value_no_one_reads() {
    // (x9 = 7; call 0x8000_2000; x9 = 8; return: the 7 is read by no one when the callee does not read x9)
    let make = |read_after: bool| {
        let mut f = Function::new(0x8000_1000);
        let b = f.start;
        let seven = f.push(b, Op::Const { ty: Type::I64, value: 7 });
        f.push(b, Op::Set(Loc::X(9), seven));
        let call = f.push(b, Op::Call { target: 0x8000_2000 });
        if read_after {
            f.push(b, Op::Get(Loc::X(9)));
        }
        let eight = f.push(b, Op::Const { ty: Type::I64, value: 8 });
        f.push(b, Op::Set(Loc::X(9), eight));
        f.terminate(b, Term::Return);
        (f, call)
    };
    let sums = |reads: u128| -> sync::Summaries { [(0x8000_2000, sync::Summary { reads })].into_iter().collect() };
    let stored = |f: &Function, call: Value, s: Option<&sync::Summaries>| {
        sync::sync(f, true, true, s).around[&call].0.contains(&Loc::X(9))
    };
    let (f, call) = make(false);
    assert!(stored(&f, call, None), "without summaries every dirty location is stored");
    assert!(!stored(&f, call, Some(&sums(Loc::X(0).bit()))), "the callee reads x0 alone");
    assert!(stored(&f, call, Some(&sums(Loc::X(9).bit()))), "the callee reads x9");
    let (f, call) = make(true);
    assert!(stored(&f, call, Some(&sums(Loc::X(0).bit()))), "the caller reads x9 after the call");
}

#[test]
fn a_summary_is_what_its_function_and_its_callees_may_read_before_writing() {
    // (f: x1 = 1; if z { call g } else { tail call h }; g reads x2, h reads x3, x1 written first)
    let mut f = Function::new(0x8000_1000);
    let (b0, b1, b2) = (f.start, f.add_block(0x8000_1004), f.add_block(0x8000_1008));
    let one = f.push(b0, Op::Const { ty: Type::I64, value: 1 });
    f.push(b0, Op::Set(Loc::X(1), one));
    let z = f.push(b0, Op::Get(Loc::Flag(Flag::Z)));
    f.terminate(
        b0,
        Term::Branch { cond: z, then: Edge::new(Dest::Block(b1), false), otherwise: Edge::new(Dest::Block(b2), false) },
    );
    f.push(b1, Op::Call { target: 0x8000_2000 });
    f.terminate(b1, Term::Return);
    f.terminate(b2, Term::Jump(Edge::new(Dest::Tail(0x8000_3000), false)));
    f.verify().unwrap();
    let r = |locs: &[Loc]| locs.iter().fold(0u128, |acc, l| acc | l.bit());
    let sums: sync::Summaries = [
        (0x8000_2000, sync::Summary { reads: r(&[Loc::X(1), Loc::X(2)]) }),
        (0x8000_3000, sync::Summary { reads: r(&[Loc::X(3)]) }),
    ]
    .into_iter()
    .collect();
    assert_eq!(sync::summarize(&f, &sums).reads, r(&[Loc::Flag(Flag::Z), Loc::X(2), Loc::X(3)]));
    // (a callee without a summary, an indirect call: everything)
    let none: sync::Summaries = [(0x8000_3000, sync::Summary { reads: 0 })].into_iter().collect();
    assert_eq!(sync::summarize(&f, &none).reads, sync::every() & !Loc::X(1).bit(), "x1 is written first");
    let mut g = Function::new(0x8000_4000);
    let b = g.start;
    let x5 = g.push(b, Op::Get(Loc::X(5)));
    g.push(b, Op::CallIndirect { target: x5, usual: None });
    g.terminate(b, Term::Return);
    assert_eq!(sync::summarize(&g, &sums).reads, sync::every());
}

#[test]
fn a_location_dropped_at_a_call_is_not_stored_on_a_way_into_an_endless_loop() {
    // (entry -> a or b; a: x9 = 7, call (reads nothing) -> m or l; b: x9 = 6 -> m or return; m -> l or c;
    // c: x9 = 8, return; l: endless. x9 is dead after a's call: no way on reads it, so no join stores it)
    let mut f = Function::new(0x8000_1000);
    let e = f.start;
    let [a, b, m, c, l, r] = [1, 2, 3, 4, 5, 6].map(|i| f.add_block(0x8000_1000 + 4 * i));
    let to = |x: BlockId| Edge::new(Dest::Block(x), false);
    let branch = |f: &mut Function, at: BlockId, then: BlockId, otherwise: BlockId| {
        let z = f.push(at, Op::Get(Loc::Flag(Flag::Z)));
        f.terminate(at, Term::Branch { cond: z, then: to(then), otherwise: to(otherwise) });
    };
    branch(&mut f, e, a, b);
    let seven = f.push(a, Op::Const { ty: Type::I64, value: 7 });
    f.push(a, Op::Set(Loc::X(9), seven));
    f.push(a, Op::Call { target: 0x8000_2000 });
    branch(&mut f, a, m, l);
    let six = f.push(b, Op::Const { ty: Type::I64, value: 6 });
    f.push(b, Op::Set(Loc::X(9), six));
    branch(&mut f, b, m, r);
    branch(&mut f, m, l, c);
    let eight = f.push(c, Op::Const { ty: Type::I64, value: 8 });
    f.push(c, Op::Set(Loc::X(9), eight));
    f.terminate(c, Term::Return);
    f.terminate(l, Term::Jump(to(l)));
    f.terminate(r, Term::Return);
    f.verify().unwrap();
    let sums: sync::Summaries = [(0x8000_2000, sync::Summary { reads: 0 })].into_iter().collect();
    for callee_saved in [true, false] {
        let s = sync::sync(&f, callee_saved, true, Some(&sums));
        assert_eq!(sync::check(&f, &s, callee_saved, Some(&sums)), Ok(()), "{f}");
    }
}

#[test]
fn a_location_read_after_a_summarized_call_is_stored_on_the_way_into_its_join_that_wrote_it() {
    // (entry -> a or b; a: x9 = 7 -> j; b -> j; j: call (reads x0), read x9, x9 = 8, return. The call must leave x9 in
    // the context for the read after it: stored on the way from a, which wrote it, as without the summaries, and not
    // at the call, which would load it on the way from b only to store it back)
    let mut f = Function::new(0x8000_1000);
    let e = f.start;
    let [a, b, j] = [1, 2, 3].map(|i| f.add_block(0x8000_1000 + 4 * i));
    let to = |x: BlockId| Edge::new(Dest::Block(x), false);
    let z = f.push(e, Op::Get(Loc::Flag(Flag::Z)));
    f.terminate(e, Term::Branch { cond: z, then: to(a), otherwise: to(b) });
    let seven = f.push(a, Op::Const { ty: Type::I64, value: 7 });
    f.push(a, Op::Set(Loc::X(9), seven));
    f.terminate(a, Term::Jump(to(j)));
    f.terminate(b, Term::Jump(to(j)));
    let call = f.push(j, Op::Call { target: 0x8000_2000 });
    let x9 = f.push(j, Op::Get(Loc::X(9)));
    f.push(j, Op::Set(Loc::X(0), x9));
    let eight = f.push(j, Op::Const { ty: Type::I64, value: 8 });
    f.push(j, Op::Set(Loc::X(9), eight));
    f.terminate(j, Term::Return);
    f.verify().unwrap();
    let sums: sync::Summaries = [(0x8000_2000, sync::Summary { reads: Loc::X(0).bit() })].into_iter().collect();
    for s in [None, Some(&sums)] {
        let r = sync::sync(&f, true, true, s);
        assert_eq!(sync::check(&f, &r, true, s), Ok(()), "{f}");
        let edge = r.edges.get(&(a.0 as usize, j.0 as usize)).cloned().unwrap_or_default();
        assert!(edge.contains(&Loc::X(9)), "summaries {}: stored on the way from a: {:?}", s.is_some(), r.edges);
        assert!(!r.around[&call].0.contains(&Loc::X(9)), "summaries {}: not at the call", s.is_some());
        assert!(!r.entry.contains(&Loc::X(9)), "summaries {}: no way loads x9 to store it back", s.is_some());
    }
}
