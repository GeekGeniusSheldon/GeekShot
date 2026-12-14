//! A patch file's JSON values as the patches need them: [`crate::json::Json`] tells `1` from `1.0` only by value, but
//! a patch makes a new value an int when it is written as a whole number and a float otherwise, and a 64-bit int
//! needs its exact digits. So a patch file is read twice: first by [`strict_json::check`], which checks
//! it by every rule and limit, then by [`Value`]'s reader here, which keeps how each number was written.

use std::fmt;

use serde::de::{self, Deserialize, Deserializer, MapAccess, SeqAccess, Visitor};

use crate::json::Json;

/// A number as the text wrote it.
#[derive(Debug, Clone, Copy)]
pub(crate) struct Num {
    /// Its value.
    pub value: f64,
    /// Written as a whole number (no fraction, no exponent) that fits 64 bits: its sign and magnitude.
    pub int: Option<(bool, u64)>,
    /// The whole number the text is exactly, however it is written (`1e3`, `9007199254740993.0`), when it is one and
    /// fits an `i128`: what an integer is compared with and changed by, as `value` (a double) can round it.
    pub whole: Option<i128>,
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

/// The text read again as [`Value`]s: only after [`strict_json::check`] has checked it, so this reader keeps no limit.
/// Each number's [`Num::whole`] is read from its text.
pub(crate) fn read(body: &[u8]) -> Option<Value> {
    let mut v: Value = serde_json::from_slice(body).ok()?;
    let texts = number_texts(body);
    let mut nums = Vec::new();
    each_num(&mut v, &mut nums);
    // (the reader meets the numbers in the text's order; were the counts to differ, a number written with a fraction
    // or an exponent would keep no whole value, and so match and change no integer)
    if nums.len() == texts.len() {
        for (n, t) in nums.into_iter().zip(texts) {
            n.whole = whole_of(t);
        }
    }
    Some(v)
}

/// The numbers of `v`, in the text's order.
fn each_num<'v>(v: &'v mut Value, out: &mut Vec<&'v mut Num>) {
    match v {
        Value::Num(n) => out.push(n),
        Value::Arr(items) => items.iter_mut().for_each(|x| each_num(x, out)),
        Value::Obj(m) => m.iter_mut().for_each(|(_, x)| each_num(x, out)),
        _ => {}
    }
}

/// The text of each number of a JSON text, in order: outside its strings (a key is one), a run of `-`, `+`, `.`, `e`,
/// `E` and digits that starts with `-` or a digit.
fn number_texts(body: &[u8]) -> Vec<&[u8]> {
    let mut out = Vec::new();
    let mut i = 0;
    while i < body.len() {
        match body[i] {
            b'"' => {
                i += 1;
                while i < body.len() && body[i] != b'"' {
                    i += if body[i] == b'\\' { 2 } else { 1 };
                }
                i += 1;
            }
            b'-' | b'0'..=b'9' => {
                let start = i;
                while i < body.len() && matches!(body[i], b'-' | b'+' | b'.' | b'e' | b'E' | b'0'..=b'9') {
                    i += 1;
                }
                out.push(&body[start..i]);
            }
            _ => i += 1,
        }
    }
    out
}

/// The whole number a JSON number's text is exactly; `None` when it has a fraction or is past an `i128`.
fn whole_of(t: &[u8]) -> Option<i128> {
    let s = std::str::from_utf8(t).ok()?;
    let (neg, s) = s.strip_prefix('-').map_or((false, s), |r| (true, r));
    let (mantissa, exp) = match s.find(['e', 'E']) {
        Some(k) => (&s[..k], Some(&s[k + 1..])),
        None => (s, None),
    };
    let (int, frac) = mantissa.split_once('.').unwrap_or((mantissa, ""));
    let digits = format!("{int}{frac}");
    let sig = digits.trim_start_matches('0').trim_end_matches('0');
    if sig.is_empty() {
        return Some(0);
    }
    // (the power of ten the significant digits are scaled by: the exponent, less the fraction's digits, plus the
    // zeros trimmed off the end. An exponent too long for an i64 is past an i128 or leaves a fraction either way)
    let exp: i64 = match exp {
        Some(e) => e.strip_prefix('+').unwrap_or(e).parse().ok()?,
        None => 0,
    };
    let trailing = digits.len() - digits.trim_end_matches('0').len();
    let scale = exp.checked_sub(i64::try_from(frac.len()).ok()?)?.checked_add(i64::try_from(trailing).ok()?)?;
    if scale < 0 || i64::try_from(sig.len()).ok()?.checked_add(scale)? > 39 {
        return None;
    }
    let mut v: i128 = sig.parse().ok()?;
    for _ in 0..scale {
        v = v.checked_mul(10)?;
    }
    Some(if neg { -v } else { v })
}

struct ValueVisitor;

impl<'de> Deserialize<'de> for Value {
    fn deserialize<D: Deserializer<'de>>(d: D) -> Result<Value, D::Error> {
        d.deserialize_any(ValueVisitor)
    }
}

impl<'de> Visitor<'de> for ValueVisitor {
    type Value = Value;

    fn expecting(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("a JSON value")
    }
    fn visit_bool<E: de::Error>(self, v: bool) -> Result<Value, E> {
        Ok(Value::Bool(v))
    }
    // (serde_json gives a whole number that fits 64 bits to visit_u64 or, when negative, visit_i64; anything written
    // with a fraction or an exponent, and a whole number past 64 bits, to visit_f64)
    fn visit_u64<E: de::Error>(self, v: u64) -> Result<Value, E> {
        Ok(Value::Num(Num { value: v as f64, int: Some((false, v)), whole: Some(v.into()) }))
    }
    fn visit_i64<E: de::Error>(self, v: i64) -> Result<Value, E> {
        Ok(Value::Num(Num { value: v as f64, int: Some((v < 0, v.unsigned_abs())), whole: Some(v.into()) }))
    }
    fn visit_f64<E: de::Error>(self, v: f64) -> Result<Value, E> {
        Ok(Value::Num(Num { value: v, int: None, whole: None }))
    }
    fn visit_str<E: de::Error>(self, v: &str) -> Result<Value, E> {
        Ok(Value::Str(v.to_owned()))
    }
    fn visit_string<E: de::Error>(self, v: String) -> Result<Value, E> {
        Ok(Value::Str(v))
    }
    fn visit_unit<E: de::Error>(self) -> Result<Value, E> {
        Ok(Value::Null)
    }
    fn visit_seq<A: SeqAccess<'de>>(self, mut seq: A) -> Result<Value, A::Error> {
        let mut v = Vec::new();
        while let Some(x) = seq.next_element()? {
            v.push(x);
        }
        Ok(Value::Arr(v))
    }
    fn visit_map<A: MapAccess<'de>>(self, mut map: A) -> Result<Value, A::Error> {
        let mut m = Vec::new();
        while let Some((k, v)) = map.next_entry::<String, Value>()? {
            m.push((k, v));
        }
        Ok(Value::Obj(m))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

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
