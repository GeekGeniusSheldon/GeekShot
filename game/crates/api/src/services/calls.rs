//! `longshot/hooks`' `call` (the unsafe tier, permission `hooks.call`): a mod calls one of the game's own functions,
//! one its `sites.toml` names in a `[[function]]` row. The build finds each as it finds a site and lists its address
//! in `mod_sites.txt` (a line: mod, hash, name, `call`, function, args, returns, note).
//!
//! A script never runs the game's code itself. The call is checked and queued with the mod's memory writes, and made
//! at the frame's serial point after `update`, in the order of the calls, on the game's main thread with its own
//! context (`guest::call_own_thread_regs`, as the engine's own calls are made); the Promise settles with the results.
//! What a pointer argument given as bytes points at lives on the guest stack, below the thread's own stack pointer, for
//! the length of the call. Nothing can stop a call once made, or undo it: a function given what it does not expect
//! crashes the game, so each function's first call is logged before it is made.
//!
//! The call is made inside a step that holds the runtime, so a serial site the function runs into cannot be told in
//! place: the visit is missed, as for any host call of a script's that reaches the game's code (`hooks.rs`).

use std::cell::RefCell;
use std::sync::Arc;

use game_sites::modsite::{Arg, ArgType};
use guest::GameFn;
use host_sys::call::Registers;
use serde_json::Value as J;
use site_table::LISTED_NAME_MAX;

use crate::bindings::resolve;
use crate::call::{CallCx, ModId, Promise};
use crate::error::{ApiError, ApiResult, ErrorClass};
use crate::value::{Json, Value};

use super::Services;
use super::hooks::{arg_bits, arg_value, parse_arg, type_name};

/// A mod's calls a frame.
pub const CALLS: usize = 16;
/// The bytes of one call's arrays, each rounded up to 16.
pub const CALL_BYTES: usize = 1024;
/// Left between the thread's stack pointer and the arrays put below it.
const STACK_GAP: u64 = 256;

thread_local! {
    static BUFFERS: RefCell<Vec<CallBuffer>> = const { RefCell::new(Vec::new()) };
}

/// An array of the call being made: the argument it was given for, and where its bytes are.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CallBuffer {
    /// The argument's name.
    pub argument: String,
    /// The bytes' address.
    pub address: u64,
    /// How many there are.
    pub len: usize,
}

/// The arrays of the call being made on this thread; empty outside one. For a stand-in for the game's function (the
/// fake game's), which writes an argument's bytes into that argument's array and nowhere else.
#[must_use]
pub fn call_buffers() -> Vec<CallBuffer> {
    BUFFERS.with_borrow(Clone::clone)
}

/// One function of the list.
#[derive(Debug, Clone)]
pub(super) struct Function {
    pub owner: String,
    pub hash: String,
    pub name: String,
    /// Its address in this build; `None` when the build did not take it.
    pub address: Option<u64>,
    pub args: Arc<[(Arg, String)]>,
    pub returns: Arc<[(Arg, String)]>,
    pub note: String,
}

/// An array given for a pointer: the argument's name, its register and its bytes.
#[derive(Debug)]
struct Array {
    name: String,
    register: u8,
    bytes: Vec<u8>,
}

/// A call checked: the function, what goes in its registers, and what comes back.
#[derive(Debug)]
struct Call {
    name: String,
    address: u64,
    registers: Registers,
    arrays: Vec<Array>,
    returns: Arc<[(Arg, String)]>,
}

/// A call waiting for the serial point.
#[derive(Debug)]
pub(crate) struct Pending {
    pub(super) owner: ModId,
    call: Call,
    promise: Promise,
}

/// Whether a line of the list is a function's (else it is a site's).
pub(super) fn is_function_line(line: &str) -> bool {
    line.split('\t').nth(3) == Some("call")
}

/// A function's line (tab-separated, 8 fields), `None` when it is not the build's.
pub(super) fn parse_function_line(line: &str) -> Option<Function> {
    let f: Vec<&str> = line.split('\t').collect();
    let [owner, hash, name, "call", at, args, returns, note] = f[..] else { return None };
    if owner.is_empty() || owner.len() >= 160 || hash.len() >= 80 || name.is_empty() || name.len() > LISTED_NAME_MAX {
        return None;
    }
    let address = match at {
        "-" => None,
        a => Some(a.strip_prefix("f_").and_then(|h| u64::from_str_radix(h, 16).ok())?),
    };
    let list = |text: &str, most: u8, most_float: u8| -> Option<Arc<[(Arg, String)]>> {
        if text == "-" {
            return Some(Arc::from([]));
        }
        let mut out = Vec::new();
        for a in text.split(',') {
            let (arg, name) = parse_arg(a)?;
            let integer = matches!(arg.reg, b'x' | b'w');
            if arg.n > if integer { most } else { most_float } || out.len() >= 17 {
                return None;
            }
            out.push((arg, name));
        }
        Some(out.into())
    };
    Some(Function {
        owner: owner.into(),
        hash: hash.into(),
        name: name.into(),
        address,
        args: list(args, 8, 7)?,
        returns: list(returns, 0, 3)?,
        note: note.into(),
    })
}

/// A script's JSON scalar as the API's value.
fn scalar(v: &J) -> Value {
    match v {
        J::Bool(b) => Value::Bool(*b),
        J::Number(n) => n.as_i64().map_or_else(|| Value::Number(n.as_f64().unwrap_or(f64::NAN)), Value::Int),
        J::String(s) => Value::String(s.clone()),
        _ => Value::Null,
    }
}

/// A result's value in the answer (a float that is not finite is null: a value holds no NaN).
fn answer_value(ty: ArgType, bits: u64) -> J {
    match arg_value(ty, ty.read(bits)) {
        Value::Bool(b) => J::Bool(b),
        Value::Int(i) => J::from(i),
        Value::Number(n) => serde_json::Number::from_f64(n).map_or(J::Null, J::Number),
        Value::String(s) => J::String(s),
        _ => J::Null,
    }
}

/// An array's item as a byte (`-0`, which a call's arguments keep the sign of, is 0).
fn byte(v: &J) -> Option<u8> {
    match v.as_u64() {
        Some(b) => b.try_into().ok(),
        None => (v.as_f64() == Some(0.0)).then_some(0),
    }
}

/// The registers and arrays `given` makes of the function's arguments: every one named, nothing else.
fn arguments(f: &Function, given: &J) -> Result<(Registers, Vec<Array>), String> {
    let J::Object(given) = given else { return Err("the arguments: an object, by name ({} for none)".into()) };
    if let Some(k) = given.keys().find(|k| !f.args.iter().any(|(_, n)| n == *k)) {
        return Err(format!("it has no argument {:?}", k.chars().take(40).collect::<String>()));
    }
    let mut registers = Registers::default();
    let mut arrays = Vec::new();
    let mut size = 0;
    for (a, name) in f.args.iter() {
        let v = given.get(name).ok_or_else(|| format!("its argument {name} is missing"))?;
        let bits = match v {
            J::Array(list) if a.ty == ArgType::Ptr => {
                let bytes: Option<Vec<u8>> = list.iter().map(byte).collect();
                let bytes = bytes
                    .filter(|b| !b.is_empty())
                    .ok_or_else(|| format!("{name}: an array of bytes, whole numbers 0 to 255, at least one"))?;
                size += bytes.len().next_multiple_of(16);
                if size > CALL_BYTES {
                    return Err(format!("{name}: a call's arrays take at most {CALL_BYTES} bytes"));
                }
                arrays.push(Array { name: name.clone(), register: a.n, bytes });
                0
            }
            v if a.ty == ArgType::F32 && v.as_f64().is_some_and(|n| !(n as f32).is_finite()) => {
                return Err(format!("{name} is past what an f32 holds"));
            }
            v => a.ty.write(arg_bits(a.ty, &scalar(v)).ok_or_else(|| format!("{name} is not a {}", type_name(a.ty)))?),
        };
        set(&mut registers, *a, bits);
    }
    Ok((registers, arrays))
}

fn set(r: &mut Registers, a: Arg, bits: u64) {
    let n = usize::from(a.n);
    match a.reg {
        b'x' | b'w' if n == 8 => r.x8 = Some(bits),
        b'x' | b'w' => r.x[n] = bits,
        _ => r.v[n] = bits,
    }
}

/// The call made, on the game's main thread: its arrays put below the stack, and what came back.
fn make(c: &Call) -> ApiResult<J> {
    let mut registers = c.registers;
    let gone = || ApiError::host(format!("the game's function {} could not be called now", c.name));
    let size: usize = c.arrays.iter().map(|a| a.bytes.len().next_multiple_of(16)).sum();
    let mut placed = Vec::new();
    // (0: the thread's own stack pointer)
    let mut frame = 0;
    if size > 0 {
        let sp = guest::own_thread_sp().ok_or_else(gone)?;
        frame = sp.checked_sub(STACK_GAP + size as u64).ok_or_else(gone)? & !0xf;
        let mut at = frame;
        for a in &c.arrays {
            guest::write_bytes(at, &a.bytes).map_err(|_| gone())?;
            set(&mut registers, Arg { reg: b'x', n: a.register, ty: ArgType::Ptr }, at);
            placed.push((a, at));
            at += a.bytes.len().next_multiple_of(16) as u64;
        }
    }
    BUFFERS.set(
        placed
            .iter()
            .map(|(a, at)| CallBuffer { argument: a.name.clone(), address: *at, len: a.bytes.len() })
            .collect(),
    );
    let got = guest::call_own_thread_regs(GameFn(c.address), frame, &registers);
    BUFFERS.set(Vec::new());
    let got = got.map_err(|_| gone())?;
    let mut out = serde_json::Map::new();
    for (a, name) in c.returns.iter() {
        let bits = if matches!(a.reg, b'x' | b'w') { got.x0 } else { got.v[usize::from(a.n)] };
        out.insert(name.clone(), answer_value(a.ty, bits));
    }
    for (a, at) in placed {
        let mut bytes = vec![0; a.bytes.len()];
        guest::read_bytes(at, &mut bytes).map_err(|_| gone())?;
        out.insert(a.name.clone(), J::from(bytes));
    }
    Ok(J::Object(out))
}

impl Services {
    /// A call checked now and queued with the frame's writes.
    pub(super) fn call_enqueue(&self, cx: &CallCx<'_>, name: &str, args: &Json, promise: Promise) -> ApiResult<()> {
        let f = {
            let h = self.hooks.borrow();
            h.functions().iter().find(|f| f.owner == cx.mod_id.as_str() && f.name == name).cloned()
        };
        let unknown = |why: String| ApiError::new(ErrorClass::UnknownName, why);
        let Some(f) = f else {
            return Err(unknown(format!(
                "no function {:?} in this game's build of the mod's sites.toml",
                name.chars().take(64).collect::<String>()
            )));
        };
        let Some(address) = f.address.filter(|a| GameFn(*a).exists()) else {
            let why = if f.note.is_empty() { "it did not resolve" } else { &f.note };
            return Err(unknown(format!("the game was not built with function {name:?}: {why}")));
        };
        let (registers, arrays) =
            arguments(&f, &args.to_value()?).map_err(|e| ApiError::argument(format!("{name:?}: {e}")))?;
        let call = Call { name: f.name, address, registers, arrays, returns: f.returns };
        self.memory_queue_call(Pending { owner: cx.mod_id.clone(), call, promise })
    }

    /// A queued call made at the serial point, and its Promise settled.
    pub(super) fn call_now(&mut self, c: Pending) {
        // (said before it is made: a call that crashes the game is the log's last word of it)
        if self.hooks.get_mut().first_call(&c.owner, &c.call.name) {
            host_sys::log::info(&format!(
                "mod runtime: {} calls the game's function {} (f_{:08x})",
                c.owner, c.call.name, c.call.address
            ));
        }
        match make(&c.call).and_then(|v| Json::from_value(&v)) {
            Ok(v) => resolve::hooks_call(c.promise, v),
            Err(e) => c.promise.reject(e),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn function(args: &str, returns: &str) -> Function {
        parse_function_line(&format!("a/b\th\tf\tcall\tf_80010000\t{args}\t{returns}\t")).unwrap()
    }

    #[test]
    fn a_functions_line_is_read() {
        let f = function("x0:ptr:it,x8:ptr:out,s0:f32:scale", "w0:i32:n,s3:f32:w");
        assert_eq!((f.address, f.args.len(), f.returns.len()), (Some(0x8001_0000), 3, 2));
        let left = parse_function_line("a/b\th\tf\tcall\t-\t-\t-\tnot found").unwrap();
        assert!(left.address.is_none() && left.args.is_empty() && left.note == "not found");
        for bad in [
            "a/b\th\tf\tcall\t80010000\t-\t-\t",
            "a/b\th\tf\tcall\tf_80010000\tx9:ptr:a\t-\t",
            "a/b\th\tf\tcall\tf_80010000\t-\tx1:ptr:a\t",
            "a/b\th\tf\tcall\tf_80010000\t-\ts4:f32:a\t",
            "a/b\th\tf\tcall\tf_80010000\t-\t-",
        ] {
            assert!(parse_function_line(bad).is_none(), "{bad}");
        }
        assert!(is_function_line("a/b\th\tf\tcall\t-") && !is_function_line("a/b\th\tf\t0\tserial"));
    }

    #[test]
    fn arguments_go_to_their_registers_at_their_types() {
        let f = function("x0:ptr:it,w1:i32:n,s0:f32:scale,d1:f64:wide,x2:u64:big,w3:bool:on,x8:ptr:out", "-");
        let given = serde_json::json!({
            "it": 0x8500_0000u64, "n": -1, "scale": 1.5, "wide": 2.5, "big": "18446744073709551615", "on": true,
            "out": [1, 2, 3],
        });
        let (r, arrays) = arguments(&f, &given).unwrap();
        assert_eq!(r.x[..4], [0x8500_0000, 0xffff_ffff, u64::MAX, 1], "a w write clears the upper half");
        assert_eq!(r.v[..2], [u64::from(1.5f32.to_bits()), 2.5f64.to_bits()]);
        assert_eq!(r.x8, Some(0), "the array's address is put there when the call is made");
        assert!(matches!(&arrays[..], [a] if a.register == 8 && a.bytes == [1, 2, 3]));
    }

    #[test]
    fn arrays_go_below_the_stack_for_the_call_and_come_back_with_the_results() {
        use host_sys::call::Returned;
        host_sys::fake::reset();
        host_sys::fake::map(0x7000_0000, 0x2000);
        host_sys::fake::set_own_sp(Some(0x7000_2000));
        host_sys::fake::add_regs_function(0x8001_0000, |sp, r| {
            // (x0 and x1 point at the arrays, both above the stack pointer the call runs on)
            assert!(sp % 16 == 0 && r.x[0] >= sp && r.x[1] == r.x[0] + 32, "{sp:#x} {r:?}");
            assert_eq!(host_sys::fake::read(r.x[0], 3), [1, 2, 3]);
            host_sys::fake::write(r.x[1], &[9, 8]);
            let mut v = [0; 4];
            v[1] = u64::from(f32::NAN.to_bits());
            v[2] = u64::from(2.5f32.to_bits());
            Returned { x0: 0xffff_ffff, v }
        });
        let f = function("x0:ptr:from,x1:ptr:to", "w0:i32:n,s1:f32:bad,s2:f32:good");
        let given =
            serde_json::json!({ "from": vec![1u8, 2, 3].into_iter().chain([0; 17]).collect::<Vec<_>>(), "to": [0, 0] });
        let (registers, arrays) = arguments(&f, &given).unwrap();
        let call = Call { name: f.name, address: 0x8001_0000, registers, arrays, returns: f.returns };
        let out = make(&call).unwrap();
        assert_eq!((&out["n"], &out["bad"], &out["good"]), (&J::from(-1), &J::Null, &J::from(2.5)));
        assert_eq!(out["to"], serde_json::json!([9, 8]));
        assert_eq!(out["from"].as_array().map(Vec::len), Some(20));
        // (no such function, and no guest thread: refused, never run)
        assert!(make(&Call { address: 0x8001_0004, ..call }).is_err());
    }

    #[test]
    fn a_zero_keeps_its_sign_and_an_f32_never_turns_infinite() {
        let f = function("s0:f32:a,d1:f64:b,w0:i32:n,x1:ptr:bytes", "-");
        let given: J = serde_json::from_str(r#"{"a": -0.0, "b": -0.0, "n": -0.0, "bytes": [-0.0, 1]}"#).unwrap();
        let (r, arrays) = arguments(&f, &given).unwrap();
        assert_eq!(r.v[..2], [u64::from((-0.0f32).to_bits()), (-0.0f64).to_bits()]);
        assert_eq!((r.x[0], &arrays[0].bytes[..]), (0, &[0u8, 1][..]));
        let f = function("s0:f32:a,d1:f64:b", "-");
        for past in [1e40, -1e40] {
            let e = arguments(&f, &serde_json::json!({"a": past, "b": 0})).unwrap_err();
            assert!(e.contains("past what an f32 holds"), "{e}");
        }
        assert!(arguments(&f, &serde_json::json!({"a": f32::MAX, "b": 1e40})).is_ok(), "an f64 holds it");
    }

    #[test]
    fn arguments_that_do_not_fit_are_refused() {
        let f = function("x0:ptr:it,w1:u8:n", "-");
        let why = |v: serde_json::Value| arguments(&f, &v).unwrap_err();
        assert!(why(serde_json::json!({"it": 1})).contains("n is missing"));
        assert!(why(serde_json::json!({"it": 1, "n": 256})).contains("n is not a u8"));
        assert!(why(serde_json::json!({"it": 1, "n": 1, "m": 1})).contains("no argument \"m\""));
        assert!(why(serde_json::json!({"it": [], "n": 1})).contains("at least one"));
        assert!(why(serde_json::json!({"it": [256], "n": 1})).contains("0 to 255"));
        assert!(why(serde_json::json!({"it": vec![0; CALL_BYTES + 1], "n": 1})).contains("at most"));
        assert!(why(serde_json::json!({"it": -1, "n": 1})).contains("it is not a pointer"));
        assert!(why(serde_json::json!([1])).contains("an object"));
    }
}
