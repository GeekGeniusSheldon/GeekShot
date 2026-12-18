//! Each placed hook site (the `sites` crate's [`Placed`]) as code, by its form (docs/dev/reference/hooks.md#forms),
//! over the host's ABI (game/sites.h): the site's flag byte `hos_site_on_<ident>`, its callback slot
//! `hos_site_fn_<ident>` (an `int (*)(Ctx *)`), the replaced call's `hos_site_callee`, and a data rule's value.

use crate::code::{Arg, Cond, Expr, Stmt, Target};
use mir::{Callee, FBinOp, Global, Loc, Order, Pred, Type};
use sites::{Hook, Placed, Point, RegClass, Rule};

/// The code a site adds, by where it goes.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum SiteCode {
    /// At the function's entry, before anything of its own.
    Entry(Vec<Stmt>),
    /// After the function returns, by any way out.
    Return(Vec<Stmt>),
    /// Around the whole function: its wrapper calls this host function with the context and the body.
    Wrap(String),
    /// After the instruction at `.0`.
    After(u64, Vec<Stmt>),
    /// Before the instruction at `.0`, on every way into it (a `jump` site's too).
    Before(u64, Vec<Stmt>),
    /// In place of the instruction at `.0` ([`Stmt::Insn`] where it keeps it).
    Replace(u64, Vec<Stmt>),
    /// Before the conditional branch at `.0`'s own test: [`Target::Taken`] takes it.
    Branch(u64, Vec<Stmt>),
    /// The conditional branch at `.0` taken only when its own test holds and then this holds.
    Allow(u64, Cond),
}

/// The site's flag byte tested: whether its callback is on (`on`), or off.
fn flag(ident: &str, on: bool) -> Cond {
    let pred = if on { Pred::Ne } else { Pred::Eq };
    Cond::test(pred, Expr::Global(Global::new(format!("hos_site_on_{ident}")), Type::I8), Expr::k8(0))
}

fn on(ident: &str) -> Cond {
    flag(ident, true)
}

fn slot(ident: &str) -> Callee {
    Callee::Slot(Global::new(format!("hos_site_fn_{ident}")))
}

/// The callback's arguments: the context, in which it reads the registers its site names. Those are the function's
/// reads, so that a caller that wrote one stores it before its call.
fn args(p: &Placed) -> Vec<Arg> {
    let reads = p.args.iter().map(|a| match a.class {
        RegClass::X | RegClass::W => Loc::X(a.reg),
        RegClass::S | RegClass::D => Loc::V(a.reg),
    });
    std::iter::once(Arg::Ctx).chain(reads.map(Arg::Reads)).collect()
}

/// The callback called for what it does.
fn call(p: &Placed) -> Stmt {
    Stmt::Call(slot(&p.ident), args(p), Some(Type::I32))
}

/// The callback's answer is not 0.
fn says_yes(p: &Placed) -> Cond {
    Cond::test(Pred::Ne, Expr::Call(slot(&p.ident), args(p), Type::I32), Expr::k32(0))
}

/// `if (on) fn(c);`
fn tell(p: &Placed) -> Vec<Stmt> {
    vec![Stmt::If(on(&p.ident), vec![call(p)], vec![])]
}

/// `if (on && fn(c)) <then>`
fn when_yes(p: &Placed, then: Stmt) -> Vec<Stmt> {
    vec![Stmt::If(on(&p.ident).and(says_yes(p)), vec![then], vec![])]
}

/// The register a rule's argument of this name is in.
fn arg(p: &Placed, name: &str, class: RegClass) -> u8 {
    p.args
        .iter()
        .find(|a| a.name.as_deref() == Some(name) && a.class == class)
        .map(|a| a.reg)
        .unwrap_or_else(|| panic!("{}: the table's check gives a rule its arguments ({name})", p.name))
}

/// A data rule's code: straight-line, its value read once (docs/dev/reference/hooks.md#inline-data-rules).
fn rule(p: &Placed, rule: Rule, symbol: &str) -> Vec<Stmt> {
    let g = Global::new(symbol);
    match rule {
        Rule::MulF32 | Rule::ScaleF32 => {
            // (the value, a float's bits; 0 is off, and for scale_f32 1.0 too: S<out> then keeps its value)
            let out = arg(p, "out", RegClass::S);
            let input = if rule == Rule::MulF32 { arg(p, "in", RegClass::S) } else { out };
            let k = Expr::Var(0);
            let mut active = k.clone().cmp(Pred::Ne, Expr::k32(0));
            if rule == Rule::ScaleF32 {
                active = active.and(k.clone().cmp(Pred::Ne, Expr::k32(0x3f80_0000)));
            }
            let product = Expr::FBin(FBinOp::Mul, Box::new(Expr::s(input)), Box::new(k.bitcast(Type::F32)));
            vec![
                Stmt::Let(0, Expr::Global(g, Type::I32)),
                Stmt::Set(Loc::V(out), active.select(product.v_of_f32(), Expr::Reg(Loc::V(out)))),
            ]
        }
        Rule::NoteU64 => vec![Stmt::SetGlobal(g, Expr::x(arg(p, "what", RegClass::X)))],
        Rule::OrU32 => {
            // (the value's bits ORed into W<out>, written as a W write is, zero-extended; 0 is off: X<out> then keeps
            //  all of its bits. Read with a relaxed atomic load: the serial point stores it while a worker thread may
            //  be running the site)
            let out = arg(p, "out", RegClass::W);
            let k = Expr::Var(0);
            let ored = Expr::x(out).trunc(Type::I32).or(k.clone()).zext(Type::I64);
            vec![
                Stmt::Let(0, Expr::GlobalAtomic(g, Type::I32, Order::Relaxed)),
                Stmt::Set(Loc::X(out), k.cmp(Pred::Ne, Expr::k32(0)).select(ored, Expr::x(out))),
            ]
        }
        _ => crate::rules::code(p, rule, symbol),
    }
}

/// The code of a placed site. `call_at` says whether the instruction at an address is a call (BL, BLR): a replaced
/// call's hook sets X30 first.
pub fn code(p: &Placed, call_at: impl Fn(u64) -> bool) -> SiteCode {
    let i = p.ident.as_str();
    if let Hook::Wrapper { host } = &p.hook {
        // (the placement gives a wrapper to a wrap site alone)
        assert_eq!(p.point, Point::Wrap, "{}: a wrapper at {:?}", p.name, p.point);
        return SiteCode::Wrap(host.clone());
    }
    if let Hook::Rule { rule: r, symbol, .. } = &p.hook {
        let c = rule(p, *r, symbol);
        return match p.point {
            Point::Entry { .. } => SiteCode::Entry(c),
            Point::Return => SiteCode::Return(c),
            Point::After { pc } => SiteCode::After(pc, c),
            Point::Before { pc } => SiteCode::Before(pc, c),
            // (the table's check keeps rules to the four forms above)
            _ => unreachable!("{}: a rule at {:?}", p.name, p.point),
        };
    }
    match p.point {
        Point::Entry { can_return: false } => SiteCode::Entry(tell(p)),
        Point::Entry { can_return: true } => SiteCode::Entry(when_yes(p, Stmt::Return)),
        Point::Return => SiteCode::Return(tell(p)),
        // (a wrap site has its wrapper: above)
        Point::Wrap => unreachable!("{}: a wrap site with no wrapper", p.name),
        Point::After { pc } => SiteCode::After(pc, tell(p)),
        Point::Before { pc } => SiteCode::Before(pc, tell(p)),
        Point::Jump { pc, to } => SiteCode::Before(pc, when_yes(p, Stmt::Goto(Target::Pc(to)))),
        Point::Branch { pc } => SiteCode::Branch(pc, when_yes(p, Stmt::Goto(Target::Taken))),
        Point::Allow { pc } => SiteCode::Allow(pc, flag(i, false).or(says_yes(p))),
        Point::Replace { pc, callee } => SiteCode::Replace(pc, replace(p, pc, callee, call_at(pc))),
    }
}

/// `if (on) { [x30 = return address; hos_site_callee = callee;] fn(c); } else { the instruction }`: for a call, X30 its
/// return address first, as the call would set it, and for a bl the function the lift calls there (past PLT stubs) on
/// the thread, for the callback to call by what this build's code calls.
fn replace(p: &Placed, pc: u64, callee: Option<u64>, is_call: bool) -> Vec<Stmt> {
    let mut on_code = Vec::new();
    if is_call {
        on_code.push(Stmt::Set(Loc::X(30), Expr::k64(pc + 4)));
    }
    if let Some(c) = callee {
        on_code.push(Stmt::SetGlobal(Global::thread_local("hos_site_callee"), Expr::k64(c)));
    }
    on_code.push(call(p));
    vec![Stmt::If(on(&p.ident), on_code, vec![Stmt::Insn])]
}
