//! A patch file's JSON values as the patches need them: [`crate::json::Json`] tells `1` from `1.0` only by value, but
//! a patch makes a new value an int when it is written as a whole number and a float otherwise, and a 64-bit int
//! needs its exact digits. So each number keeps, from its text as [`strict_json`] read it, how it was written.

use strict_json::{JsonError, Kind, Node, Rules};

use crate::json::Json;

/// A number as the text wrote it.
#[derive(Debug, Clone, Copy)]
pub(crate) struct Num {
    /// Its value.
    pub value: f64,
    /// Written as a whole number (no fraction, no exponent) that fits 64 bits: its sign and magnitude. `-0` and a
    /// whole number past 64 bits are none.
    pub int: Option<(bool, u64)>,
    /// The whole number the text is exactly, however it is written (`1e3`, `9007199254740993.0`), when it is one and
    /// fits an `i128`: what an integer is compared with and changed by, as `value` (a double) can round it.
    pub whole: Option<i128>,
    /// Why `value` is not the number the text wrote, when it is not: a whole number past 64 bits, a whole number a
    /// double does not hold exactly, or a nonzero number so small it reads as 0.
    pub lossy: Option<&'static str>,
}

impl PartialEq for Num {
    /// The C's equality: the same form, the same value and the same sign (so 0.0 and -0.0 differ).
    fn eq(&self, other: &Num) -> bool {
        self.int == other.int && self.value.to_bits() == other.value.to_bits()
    }
}

/// A JSON value with its numbers as written. An object's members keep the text's order.
#[derive(Debug, Clone, PartialEq)]
pub(crate) enum Value {
    Null,
    Bool(bool),
    Num(Num),
    Str(String),
    Arr(Vec<Value>),
    Obj(Vec<(String, Value)>),
}

impl Value {
    /// An object's member of `key`.
    pub fn get(&self, key: &str) -> Option<&Value> {
        match self {
            Value::Obj(m) => m.iter().find(|(k, _)| k == key).map(|(_, v)| v),
            _ => None,
        }
    }
    /// A string's text.
    pub fn as_str(&self) -> Option<&str> {
        if let Value::Str(s) = self { Some(s) } else { None }
    }
    /// A number's value.
    pub fn as_f64(&self) -> Option<f64> {
        if let Value::Num(n) = self { Some(n.value) } else { None }
    }
    /// Its size as a patch writes it, in bytes: 8 a value (a number, bool, null, string, array or object), and each
    /// string's and key's bytes. What [`super::WRITES`] counts.
    pub fn size(&self) -> usize {
        8 + match self {
            Value::Null | Value::Bool(_) | Value::Num(_) => 0,
            Value::Str(s) => s.len(),
            Value::Arr(v) => v.iter().map(Value::size).sum::<usize>(),
            Value::Obj(m) => m.iter().map(|(k, v)| k.len() + v.size()).sum::<usize>(),
        }
    }
    /// The same value as plain JSON.
    pub fn to_json(&self) -> Json {
        match self {
            Value::Null => Json::Null,
            Value::Bool(b) => Json::Bool(*b),
            Value::Num(n) => Json::Number(n.value),
            Value::Str(s) => Json::String(s.clone()),
            Value::Arr(v) => Json::Array(v.iter().map(Value::to_json).collect()),
            Value::Obj(m) => Json::Object(m.iter().map(|(k, v)| (k.clone(), v.to_json())).collect()),
        }
    }
}

/// A patch file's text read by [`Rules::CONTENT`], with no cap of members but [`super::MAX`] (the C's reader had none;
/// the ops' own is [`super::OPS`]).
pub(crate) fn read(text: &[u8]) -> Result<Value, JsonError> {
    let root = strict_json::parse_bytes(text, Rules { members: Some(super::MAX), ..Rules::CONTENT })?;
    Ok(of(root, text))
}

fn of(n: Node, text: &[u8]) -> Value {
    match n.kind {
        Kind::Null => Value::Null,
        Kind::Bool(b) => Value::Bool(b),
        // (a number's text is ASCII digits, signs, '.' and 'e')
        Kind::Number(v) => Value::Num(num(v, std::str::from_utf8(&text[n.start..n.end]).unwrap_or_default())),
        Kind::String(s) => Value::Str(s),
        Kind::Array(v) => Value::Arr(v.into_iter().map(|x| of(x, text)).collect()),
        Kind::Object(m) => Value::Obj(m.into_iter().map(|(k, x)| (k, of(x, text))).collect()),
    }
}

/// The number of the text `t`, whose value is `value`.
fn num(value: f64, t: &str) -> Num {
    let (neg, digits) = t.strip_prefix('-').map_or((false, t), |d| (true, d));
    let written_whole = !t.contains(['.', 'e', 'E']);
    // (digits alone; a negative one from -1 down to -2^63, so -0 is a float)
    let int = digits.parse::<u64>().ok().filter(|&m| !neg || (m != 0 && m <= 1 << 63)).map(|m| (neg, m));
    let exact = whole_magnitude(digits);
    let whole = match exact {
        Some(Some(m)) => i128::try_from(m).ok().map(|m| if neg { -m } else { m }),
        _ => None,
    };
    Num { value, int, whole, lossy: lossy(t, value, written_whole, exact) }
}

/// [`Num::lossy`] of the text `t` (`exact`: its [`whole_magnitude`]).
#[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
fn lossy(t: &str, value: f64, written_whole: bool, exact: Option<Option<u128>>) -> Option<&'static str> {
    if written_whole && t.parse::<i64>().is_err() && t.parse::<u64>().is_err() {
        return Some("a whole number past 64 bits");
    }
    if let Some(Some(m)) = exact
        && Some(value.abs()).filter(|&v| v < 2f64.powi(128)).map(|v| v as u128) != Some(m)
    {
        return Some("a whole number a double does not hold exactly (past 2^53 it skips some)");
    }
    let mantissa = t.trim_start_matches('-').split(['e', 'E']).next().unwrap_or_default();
    (value == 0.0 && mantissa.bytes().any(|c| (b'1'..=b'9').contains(&c))).then_some("a number so small it reads as 0")
}

/// A number's text (its sign left off) that is whole by its value, as written: its value, `Some(None)` for one past
/// u128 (past any float's range); `None` for one with a fraction (or an exponent past i64).
fn whole_magnitude(t: &str) -> Option<Option<u128>> {
    let (mantissa, exp) = t.split_once(['e', 'E']).unwrap_or((t, "0"));
    let (int, frac) = mantissa.split_once('.').unwrap_or((mantissa, ""));
    let digits = || int.bytes().chain(frac.bytes());
    let n = int.len() + frac.len();
    let zeros = digits().rev().take_while(|&c| c == b'0').count();
    if zeros == n {
        return Some(Some(0));
    }
    let exp: i64 = exp.parse().ok()?;
    let shift = exp.checked_sub(i64::try_from(frac.len()).ok()?)?.checked_add(i64::try_from(zeros).ok()?)?;
    if shift < 0 {
        return None;
    }
    let mut v: u128 = 0;
    for c in digits().take(n - zeros) {
        let Some(next) = v.checked_mul(10).and_then(|v| v.checked_add(u128::from(c - b'0'))) else { return Some(None) };
        v = next;
    }
    for _ in 0..shift {
        let Some(next) = v.checked_mul(10) else { return Some(None) };
        v = next;
    }
    Some(Some(v))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The numbers of `v`, in the text's order.
    fn each_num<'v>(v: &'v mut Value, out: &mut Vec<&'v mut Num>) {
        match v {
            Value::Num(n) => out.push(n),
            Value::Arr(items) => items.iter_mut().for_each(|x| each_num(x, out)),
            Value::Obj(m) => m.iter_mut().for_each(|(_, x)| each_num(x, out)),
            _ => {}
        }
    }

    #[test]
    fn keeps_how_numbers_were_written() {
        let v = read(br#"[1, 1.0, -5, 18446744073709551615, 1e3]"#).unwrap();
        let Value::Arr(v) = v else { panic!() };
        let ints: Vec<_> = v.iter().map(|x| if let Value::Num(n) = x { n.int } else { None }).collect();
        assert_eq!(ints, [Some((false, 1)), None, Some((true, 5)), Some((false, u64::MAX)), None]);
        assert_ne!(v[0], v[1], "1 and 1.0 are not the same value to a patch");
    }

    #[test]
    fn keeps_each_numbers_exact_whole_value() {
        let mut v = read(
            br#"{"a": [9007199254740993.0, 1e3, -2.50e1, 1.5, 0e99999999999999999999, 1e40, 18446744073709551615],
                 "k\"1e5": {"c": 9.007199254740993e15, "d": 1.8446744073709551615E+19, "e": -0.5e1}}"#,
        )
        .unwrap();
        let mut nums = Vec::new();
        each_num(&mut v, &mut nums);
        let wholes: Vec<_> = nums.iter().map(|n| n.whole).collect();
        let max = Some(i128::from(u64::MAX));
        assert_eq!(
            wholes,
            [
                Some(9_007_199_254_740_993),
                Some(1000),
                Some(-25),
                None,
                Some(0),
                None,
                max,
                Some(9_007_199_254_740_993),
                max,
                Some(-5)
            ]
        );
    }

    #[test]
    fn keeps_the_members_order() {
        let v = read(br#"{"b": 1, "a": "x"}"#).unwrap();
        let Value::Obj(m) = &v else { panic!() };
        assert_eq!(m[0].0, "b");
        assert_eq!(v.get("a").and_then(Value::as_str), Some("x"));
        assert_eq!(v.to_json().get("b"), Some(&Json::Number(1.0)));
    }
}
