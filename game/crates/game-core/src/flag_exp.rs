//! The game's BoolExp flags (`flags.evaluate`): flags the game never stores, each a rule over other flags that is worked
//! out when a check asks (`SageOfForest_IsCompleted_Exp` is "`Step_SageOfForest` is `Complete`"). The event flows ask
//! them with `GameDataActor`'s `EventQueryIsGameDataBoolExp`. Read-only, and pure: the rules come from the player's
//! `GameDataList` (its `BoolExp` table, and its `Enum` table for the enums' value orders), the flags' values from a
//! callback, so it is tested without the game.
//!
//! **A rule** is postfix over a stack of yes/no: each entry an opcode and its operands (a flag's hash, then a value).
//! Read off the table's shape and its named entries (2026-12, build e0f3ccfa):
//!
//! | Opcode | Operands | Pushes |
//! |---|---|---|
//! | 0 | a Bool flag | its value |
//! | 10 | a BoolExp | its rule's answer |
//! | 1, 11, 12 | an Enum flag; then opcode 2 with a value's hash | the flag `==`, before or after that value (the enum's order: `<`, `>`) |
//! | 15, 18, 19 | an Int flag; then opcode 16 with a number | the flag `==`, `<`, `!=` that number |
//! | 3, 4 | (two answers) | and, or |
//! | 5 | (one answer) | not |
//! | 8 | a BoolArray flag and an index | (not read here: no answer) |
//!
//! Opcodes the table never uses (6, 7, 9, 13, 14, 17) and BoolArray reads make the rule unanswered (`None`), as does a
//! flag that cannot be read: an answer is never a guess.

use std::collections::HashMap;

use crate::flags::FlagKind;

/// Nested rules followed, at most (the game's are two deep; a loop in a broken table stops here).
const DEPTH_MAX: u32 = 16;
/// A rule's entries, at most (the game's longest is 20).
const OPS_MAX: usize = 256;

/// One entry of a rule: its opcode, its operand (a flag's hash or a value), and a third word (a BoolArray's index).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Op {
    /// What it does (the table above).
    pub code: u32,
    /// Its operand: a flag's hash, an enum value's hash, or a number.
    pub operand: u32,
    /// A BoolArray's index, else 0.
    pub extra: u32,
}

/// The game's BoolExp rules and its enums' value orders.
#[derive(Debug, Clone, Default)]
pub struct Table {
    exps: HashMap<u32, Vec<Op>>,
    /// An Enum flag's values' hashes and names, in the game's order.
    enums: HashMap<u32, Vec<(u32, String)>>,
    /// An EnumArray flag's, as an Enum's (`flags.enumArray`; no rule reads them).
    enum_arrays: HashMap<u32, Vec<(u32, String)>>,
}

impl Table {
    /// A rule, by the BoolExp's hash.
    pub fn add_exp(&mut self, hash: u32, ops: Vec<Op>) {
        self.exps.insert(hash, ops);
    }

    /// An Enum flag's values (their hashes and names, in the game's order).
    pub fn add_enum(&mut self, hash: u32, values: Vec<(u32, String)>) {
        self.enums.insert(hash, values);
    }

    /// An EnumArray flag's values (their hashes and names, in the game's order).
    pub fn add_enum_array(&mut self, hash: u32, values: Vec<(u32, String)>) {
        self.enum_arrays.insert(hash, values);
    }

    /// Whether an EnumArray flag has that hash.
    #[must_use]
    pub fn is_enum_array(&self, hash: u32) -> bool {
        self.enum_arrays.contains_key(&hash)
    }

    fn values_of(&self, hash: u32) -> Option<&Vec<(u32, String)>> {
        self.enums.get(&hash).or_else(|| self.enum_arrays.get(&hash))
    }

    /// Whether a BoolExp has that hash.
    #[must_use]
    pub fn has_exp(&self, hash: u32) -> bool {
        self.exps.contains_key(&hash)
    }

    /// An Enum or EnumArray flag's values' names in the game's order, `None` when no such flag has that hash.
    #[must_use]
    pub fn enum_values(&self, hash: u32) -> Option<impl Iterator<Item = &str>> {
        self.values_of(hash).map(|v| v.iter().map(|(_, n)| n.as_str()))
    }

    /// The name of an Enum or EnumArray flag's value (as the game stores it: the name's hash), `None` when it is not
    /// one of its.
    #[must_use]
    pub fn enum_name(&self, hash: u32, value: u32) -> Option<&str> {
        self.values_of(hash)?.iter().find(|(h, _)| *h == value).map(|(_, n)| n.as_str())
    }

    /// The BoolExp's answer now: `read` gives a flag's value (a Bool 0 or 1, an Int, an Enum its value's hash).
    /// `None`: no such BoolExp, or it could not be answered (a flag not read, an opcode not known, a BoolArray).
    pub fn evaluate(&self, hash: u32, read: &mut dyn FnMut(FlagKind, u32) -> Option<i64>) -> Option<bool> {
        self.eval(hash, read, 0)
    }

    fn eval(&self, hash: u32, read: &mut dyn FnMut(FlagKind, u32) -> Option<i64>, depth: u32) -> Option<bool> {
        if depth >= DEPTH_MAX {
            return None;
        }
        let ops = self.exps.get(&hash)?;
        if ops.len() > OPS_MAX {
            return None;
        }
        let mut stack: Vec<bool> = Vec::new();
        let mut i = 0;
        while i < ops.len() {
            let op = ops[i];
            let value = match op.code {
                0 => read(FlagKind::Bool, op.operand)? != 0,
                10 => self.eval(op.operand, read, depth + 1)?,
                1 | 11 | 12 => {
                    let with = ops.get(i + 1).filter(|o| o.code == 2)?;
                    i += 1;
                    let order = self.enums.get(&op.operand)?;
                    let at = |h: u32| order.iter().position(|(v, _)| *v == h);
                    let now = u32::try_from(read(FlagKind::Enum, op.operand)?).ok()?;
                    match op.code {
                        1 => now == with.operand,
                        11 => at(now)? < at(with.operand)?,
                        // (after is strictly after: at Ready, `MiniGame_HitTarget_IsAfter_Ready_Exp` is no in game)
                        _ => at(now)? > at(with.operand)?,
                    }
                }
                15 | 18 | 19 => {
                    let with = ops.get(i + 1).filter(|o| o.code == 16)?;
                    i += 1;
                    // (the number is a signed 32-bit word)
                    let n = i64::from(with.operand as i32);
                    let now = read(FlagKind::Int, op.operand)?;
                    match op.code {
                        15 => now == n,
                        18 => now < n,
                        _ => now != n,
                    }
                }
                3 | 4 => {
                    let (b, a) = (stack.pop()?, stack.pop()?);
                    if op.code == 3 { a && b } else { a || b }
                }
                5 => !stack.pop()?,
                _ => return None,
            };
            stack.push(value);
            i += 1;
        }
        // (a well-formed rule leaves one answer)
        (stack.len() == 1).then(|| stack[0])
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn op(code: u32, operand: u32) -> Op {
        Op { code, operand, extra: 0 }
    }

    /// Flags by kind and hash, as a read gives them.
    fn reader(flags: &[(FlagKind, u32, i64)]) -> impl FnMut(FlagKind, u32) -> Option<i64> + '_ {
        move |k, h| flags.iter().find(|f| f.0 == k && f.1 == h).map(|f| f.2)
    }

    fn table() -> Table {
        let mut t = Table::default();
        // Step: NotReady, Ready, Step01, Complete (hashes 100..103)
        t.add_enum(
            7,
            ["NotReady", "Ready", "Step01", "Complete"].iter().zip(100..).map(|(n, h)| (h, (*n).to_owned())).collect(),
        );
        t.add_exp(1, vec![op(1, 7), op(2, 103)]); // Step == Complete
        t.add_exp(2, vec![op(12, 7), op(2, 101)]); // Step after Ready
        t.add_exp(3, vec![op(11, 7), op(2, 101), op(5, 0), op(12, 7), op(2, 102), op(5, 0), op(3, 0)]); // Ready..Step01
        t.add_exp(4, vec![op(0, 50), op(10, 1), op(5, 0), op(3, 0)]); // a Bool and not exp 1
        t.add_exp(5, vec![op(15, 60), op(16, 15), op(18, 61), op(16, 1), op(5, 0), op(4, 0)]); // i == 15 or !(j < 1)
        t.add_exp(6, vec![op(19, 60), op(16, (-1i32) as u32)]); // i != -1
        t.add_exp(7, vec![Op { code: 8, operand: 70, extra: 2 }]); // a BoolArray
        t.add_exp(8, vec![op(10, 8)]); // itself
        t.add_exp(9, vec![op(0, 50), op(0, 50)]); // two answers left
        t
    }

    #[test]
    fn enums_compare_by_the_game_order() {
        let t = table();
        let at = |v: i64| [(FlagKind::Enum, 7, v)];
        assert_eq!(t.evaluate(1, &mut reader(&at(103))), Some(true));
        assert_eq!(t.evaluate(1, &mut reader(&at(102))), Some(false));
        // (after is strictly after: at Ready itself, no)
        assert_eq!(t.evaluate(2, &mut reader(&at(102))), Some(true));
        assert_eq!(t.evaluate(2, &mut reader(&at(103))), Some(true));
        assert_eq!(t.evaluate(2, &mut reader(&at(101))), Some(false));
        assert_eq!(t.evaluate(2, &mut reader(&at(100))), Some(false));
        let range: Vec<_> = (100..104).map(|v| t.evaluate(3, &mut reader(&at(v))).unwrap()).collect();
        assert_eq!(range, [false, true, true, false]);
        // (a value that is not the enum's: no answer)
        assert_eq!(t.evaluate(2, &mut reader(&at(999))), None);
        assert_eq!(t.enum_name(7, 102), Some("Step01"));
        assert_eq!(t.enum_values(7).map(Iterator::count), Some(4));
    }

    #[test]
    fn bools_ints_and_nesting() {
        let t = table();
        let f = |b: i64, e: i64| [(FlagKind::Bool, 50, b), (FlagKind::Enum, 7, e)];
        assert_eq!(t.evaluate(4, &mut reader(&f(1, 100))), Some(true));
        assert_eq!(t.evaluate(4, &mut reader(&f(1, 103))), Some(false));
        assert_eq!(t.evaluate(4, &mut reader(&f(0, 100))), Some(false));
        let i = |a: i64, b: i64| [(FlagKind::Int, 60, a), (FlagKind::Int, 61, b)];
        assert_eq!(t.evaluate(5, &mut reader(&i(15, 0))), Some(true));
        assert_eq!(t.evaluate(5, &mut reader(&i(3, 0))), Some(false));
        assert_eq!(t.evaluate(5, &mut reader(&i(3, 2))), Some(true));
        assert_eq!(t.evaluate(6, &mut reader(&i(-1, 0))), Some(false));
        assert_eq!(t.evaluate(6, &mut reader(&i(0, 0))), Some(true));
    }

    #[test]
    fn what_cannot_be_answered_is_none() {
        let t = table();
        assert_eq!(t.evaluate(99, &mut reader(&[])), None, "no such BoolExp");
        assert_eq!(t.evaluate(1, &mut reader(&[])), None, "a flag not read");
        assert_eq!(t.evaluate(7, &mut reader(&[(FlagKind::Bool, 70, 1)])), None, "a BoolArray");
        assert_eq!(t.evaluate(8, &mut reader(&[])), None, "a loop");
        assert_eq!(t.evaluate(9, &mut reader(&[(FlagKind::Bool, 50, 1)])), None, "not one answer");
        let mut odd = Table::default();
        odd.add_exp(1, vec![op(13, 60), op(16, 0)]);
        assert_eq!(odd.evaluate(1, &mut reader(&[(FlagKind::Int, 60, 0)])), None, "an unknown opcode");
    }
}
