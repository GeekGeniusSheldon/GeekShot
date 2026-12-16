//! The fake game's build of the mod's own hook sites (`longshot/hooks`, the unsafe tier): its `sites.toml` read by the
//! builder's own reader (`sites::modsites`), and the build's list (`mod_sites.txt`) written as the builder writes it,
//! each site given a slot of the pool (or none, with why, for a mod a test says the build did not take:
//! `game.sites.notBuilt`). The API's hooks service reads that list as the game reads it at start. A test reaches a
//! site as the game's code would (`game.sites.reach`): the slot's registers set from the arguments, and the slot's
//! call made, the hooks service deciding what runs then and what is told at the next frame.
//!
//! A function the mod calls (`[[function]]`) gets an address of the fake game's, where a stand-in records the
//! arguments it is called with (`game.sites.calls`) and gives back what the test said (`game.sites.answer`).

use std::cell::RefCell;
use std::path::Path;
use std::rc::Rc;

use api::services::calls::CallBuffer;
use host_sys::call::{Registers, Returned};
use serde_json::{Value as J, json};
use sites::modsites::{self, FunctionRow, ListRow, ModSite, SiteRow};
use sites::{Arg, Form, Shape, Thread};

/// Where the fake game's functions are: addresses nothing else of it uses.
const FUNCTIONS_AT: u64 = 0x7f00_0000;

/// The mod's sites as the fake build placed them: each site's name, slot and arguments.
#[derive(Debug, Default)]
pub struct Sites {
    built: Vec<(String, Option<usize>, Vec<sites::Arg>)>,
    functions: Vec<(String, Rc<RefCell<Function>>)>,
}

/// One function of the mod's as the fake game stands in for it.
#[derive(Debug, Default)]
struct Function {
    args: Vec<Arg>,
    returns: Vec<Arg>,
    /// The arguments of each call, by name.
    calls: Vec<J>,
    /// What the next calls give back, by name.
    answer: serde_json::Map<String, J>,
}

/// A value's bits as an argument of type `d` holds them.
fn bits_of(d: &Arg, v: Option<&J>) -> u64 {
    match v {
        Some(J::Bool(b)) => u64::from(*b),
        Some(J::Number(n)) if d.ty.name() == "f32" => u64::from((n.as_f64().unwrap_or(0.0) as f32).to_bits()),
        Some(J::Number(n)) if d.ty.name() == "f64" => n.as_f64().unwrap_or(0.0).to_bits(),
        Some(J::Number(n)) => n.as_u64().or_else(|| n.as_i64().map(|i| i as u64)).unwrap_or(0),
        Some(J::String(s)) => s.parse::<u64>().or_else(|_| s.parse::<i64>().map(|i| i as u64)).unwrap_or(0),
        _ => 0,
    }
}

/// A register's bits read as the argument's type.
fn value_of(d: &Arg, bits: u64) -> J {
    match d.ty.name() {
        "bool" => json!(bits as u8 != 0),
        "f32" => json!(f32::from_bits(bits as u32)),
        "f64" => json!(f64::from_bits(bits)),
        "i8" => json!(bits as u8 as i8),
        "i16" => json!(bits as u16 as i16),
        "i32" => json!(bits as u32 as i32),
        "u8" => json!(bits as u8),
        "u16" => json!(bits as u16),
        "u32" => json!(bits as u32),
        "i64" => json!((bits as i64).to_string()),
        "u64" => json!(bits.to_string()),
        _ => json!(bits),
    }
}

impl Function {
    /// One call: the arguments recorded; the answer's results in their registers, and an array it gives for a pointer
    /// argument written into the array the call gave for that argument (`buffers`), nowhere else.
    fn call(&mut self, r: &Registers, buffers: &[CallBuffer]) -> Returned {
        let mut seen = serde_json::Map::new();
        for d in &self.args {
            let Some(name) = &d.name else { continue };
            let n = usize::from(d.reg);
            let bits = match d.class.letter() {
                'x' | 'w' if n == 8 => r.x8.unwrap_or(0),
                'x' | 'w' => r.x[n],
                _ => r.v[n],
            };
            if let Some(J::Array(bytes)) = self.answer.get(name) {
                let bytes: Vec<u8> = bytes.iter().map(|b| b.as_u64().unwrap_or(0) as u8).collect();
                // (by the argument, never by the address: a number passed for a pointer may be any array's)
                match buffers.iter().find(|b| b.argument == *name) {
                    Some(b) if bytes.len() <= b.len => host_sys::fake::write(b.address, &bytes),
                    Some(b) => host_sys::log::warn(&format!(
                        "sites.answer: {name} is {} bytes, the call gave an array of {}: not written",
                        bytes.len(),
                        b.len
                    )),
                    None => host_sys::log::warn(&format!(
                        "sites.answer: the call gave no array for {name}: its bytes are not written"
                    )),
                }
            }
            seen.insert(name.clone(), value_of(d, bits));
        }
        self.calls.push(J::Object(seen));
        let mut out = Returned::default();
        for d in &self.returns {
            let bits = bits_of(d, d.name.as_deref().and_then(|n| self.answer.get(n)));
            match d.class.letter() {
                'x' | 'w' => out.x0 = bits,
                _ => out.v[usize::from(d.reg)] = bits,
            }
        }
        out
    }
}

/// The fake build's list of the mod's sites, its text (`None`: the mod has no `sites.toml`, or one the build cannot
/// read; a test of such a mod reads the check's message from `mod check`). `not_built`: the site the build did not
/// find, and why: the mod is then left out whole, each row with that why, as the builder leaves it.
pub fn build(root: &Path, id: &str, not_built: Option<&(String, String)>) -> Option<(String, Sites)> {
    let text = std::fs::read_to_string(root.join("sites.toml")).ok()?;
    let rows = match modsites::parse_mod_table(&text, "sites.toml") {
        Ok(r) => r,
        Err(e) => {
            host_sys::log::warn(&format!("mods: {id}: sites.toml: {e}"));
            return None;
        }
    };
    let note = not_built.map(|(name, why)| format!("{name}: {why}")).unwrap_or_default();
    let mut out = Sites::default();
    let mut list = Vec::new();
    let mut next = 0usize;
    for r in &rows {
        let row = match r {
            ModSite::Function { site, returns, .. } => {
                let address = note.is_empty().then(|| FUNCTIONS_AT + 16 * out.functions.len() as u64);
                let f = Rc::new(RefCell::new(Function {
                    args: site.args.clone(),
                    returns: returns.clone(),
                    ..Function::default()
                }));
                if let Some(at) = address {
                    let f = Rc::clone(&f);
                    host_sys::fake::add_regs_function(at, move |_, r| {
                        f.borrow_mut().call(r, &api::services::calls::call_buffers())
                    });
                }
                out.functions.push((site.name.clone(), f));
                SiteRow {
                    name: site.name.clone(),
                    slot: None,
                    thread: Thread::Serial,
                    shape: Shape::Event,
                    at: Form::Entry,
                    can_return: false,
                    rule: None,
                    args: site.args.clone(),
                    engine: None,
                    function: Some(FunctionRow { address, returns: returns.clone() }),
                }
            }
            ModSite::Own { site, .. } => {
                let slot = note.is_empty().then(|| {
                    next += 1;
                    next - 1
                });
                let c = site.code();
                out.built.push((site.name.clone(), slot, site.args.clone()));
                SiteRow {
                    name: site.name.clone(),
                    slot,
                    thread: site.thread,
                    shape: site.shape,
                    at: c.map_or(Form::Entry, |c| c.form),
                    can_return: c.is_some_and(|c| c.can_return),
                    rule: c.and_then(|c| c.rule.as_ref().map(|r| r.rule)),
                    args: site.args.clone(),
                    engine: None,
                    function: None,
                }
            }
            // (one of the game's sites by name: the builder's row of it when the build's table does not say)
            ModSite::Engine { name, target } => SiteRow {
                name: name.clone(),
                slot: None,
                thread: Thread::Worker,
                shape: Shape::Event,
                at: Form::Entry,
                can_return: false,
                rule: None,
                args: Vec::new(),
                engine: Some(target.clone()),
                function: None,
            },
        };
        list.push(ListRow { id: id.to_owned(), hash: "fake".into(), site: Some(row), note: note.clone() });
    }
    Some((modsites::list_text(&list), out))
}

impl Sites {
    fn function(&self, name: &str) -> Result<&Rc<RefCell<Function>>, String> {
        self.functions
            .iter()
            .find(|(n, _)| n == name)
            .map(|(_, f)| f)
            .ok_or_else(|| format!("sites: the mod has no function \"{name}\""))
    }

    /// What the calls of function `name` give back from now on, by name.
    pub fn answer(&self, name: &str, answer: &J) -> Result<(), String> {
        let J::Object(a) = answer else { return Err("sites.answer(name, results): the results by name".into()) };
        self.function(name)?.borrow_mut().answer = a.clone();
        Ok(())
    }

    /// The arguments of each call of function `name` so far.
    pub fn calls(&self, name: &str) -> Result<J, String> {
        Ok(J::Array(self.function(name)?.borrow().calls.clone()))
    }

    /// The game reaches site `name` with `args` (by the arguments' names): `{ answer, args, off? }`, `args` the
    /// arguments as the call left them for a site that may change them, else null.
    pub fn reach(&self, name: &str, args: &J) -> Result<J, String> {
        let Some((_, slot, defs)) = self.built.iter().find(|(n, _, _)| n == name) else {
            return Err(format!("sites.reach: the mod has no site \"{name}\""));
        };
        let Some(slot) = slot.and_then(|s| u32::try_from(s).ok()) else {
            return Ok(json!({ "answer": false, "args": null, "off": true }));
        };
        if !game_sites::modsite::fake_on(slot) {
            return Ok(json!({ "answer": false, "args": null, "off": true }));
        }
        let mut c = host_sys::Ctx::zeroed();
        for d in defs {
            let bits = bits_of(d, d.name.as_deref().and_then(|n| args.get(n)));
            let r = usize::from(d.reg);
            match d.class.letter() {
                'x' | 'w' => c.x[r] = bits,
                _ => c.vreg[r] = [bits, 0],
            }
        }
        let before = c.x;
        let before_v = c.vreg;
        let answer = game_sites::modsite::fake_call(&mut c, slot);
        // (a site's arguments come back when the call changed one: a serial filter's)
        let changed = c.x != before || c.vreg != before_v;
        let back = if changed {
            let mut o = serde_json::Map::new();
            for d in defs {
                let Some(n) = &d.name else { continue };
                let r = usize::from(d.reg);
                let bits = match d.class.letter() {
                    'x' | 'w' => c.x[r],
                    _ => c.vreg[r][0],
                };
                o.insert(n.clone(), value_of(d, bits));
            }
            J::Object(o)
        } else {
            J::Null
        };
        Ok(json!({ "answer": answer != 0, "args": back }))
    }

    /// What `hooks.setValue` set for a data rule site (0: off).
    pub fn value(&self, name: &str) -> f64 {
        self.built
            .iter()
            .find(|(n, _, _)| n == name)
            .and_then(|(_, s, _)| s.and_then(|s| u32::try_from(s).ok()))
            .map_or(0.0, |s| f64::from(game_sites::modsite::fake_value(s)))
    }
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    use crate::testing::FakeBuilder;

    const TABLE: &str = "format = 1\n[[function]]\nname = \"poke\"\ndoc = \"d\"\nsignature = \"d503201f\"\n\
                         args = [\"s0:f32:k\", \"x0:ptr:out\", \"x1:ptr:at\"]\n";

    const MAIN: &str = r#"
import { call } from "longshot/hooks";
import { after } from "longshot/time";
import log from "longshot/log";

after(1, async () => {
  const { out } = await call("poke", { k: -0, out: [1, 2], at: 4096 });
  log.info(`out ${out.join(" ")}`);
});
"#;

    const TESTS: &str = r#"
const run = async (game, assert, bytes, left) => {
  await game.frames(1);
  game.sites.answer("poke", { out: bytes, at: [7] });
  await game.frames(90);
  const [call] = game.sites.calls("poke");
  assert.ok(Object.is(call.k, -0), "the zero kept its sign");
  assert.equal(call.at, 4096);
  assert.deepEqual(game.logs.map((l) => l.text).filter((t) => t.startsWith("out ")), [left]);
};

export default {
  "an answer that fits the array is written": (game, assert) => run(game, assert, [9, 8], "out 9 8"),
  "a longer one is not": (game, assert) => run(game, assert, [9, 8, 7], "out 1 2"),
};
"#;

    #[test]
    fn an_answer_goes_into_its_own_arguments_array_and_no_other() {
        use super::*;

        host_sys::fake::reset();
        host_sys::fake::map(0x7000_0000, 0x100);
        let arg = |text: &str| Arg::parse(text).expect("an argument");
        let mut f = Function { args: vec![arg("x0:ptr:out"), arg("x1:ptr:at")], ..Function::default() };
        f.answer.insert("at".into(), json!([7, 7]));
        // (`at` was passed as a number that happens to be where `out`'s array is)
        let buffers = [CallBuffer { argument: "out".into(), address: 0x7000_0010, len: 4 }];
        let mut r = Registers::default();
        r.x[..2].copy_from_slice(&[0x7000_0010, 0x7000_0010]);
        f.call(&r, &buffers);
        assert_eq!(host_sys::fake::read(0x7000_0010, 4), [0, 0, 0, 0], "out's array is not at's to fill");
        f.answer.insert("out".into(), json!([9, 8]));
        f.call(&r, &buffers);
        assert_eq!(host_sys::fake::read(0x7000_0010, 4), [9, 8, 0, 0]);
    }

    #[test]
    fn a_call_keeps_a_zeros_sign_and_an_answer_stays_inside_its_array() {
        let s = crate::lint::test_mod(
            "own-sites-call",
            json!({"permissions": ["hooks.call"]}),
            &[("sites.toml", TABLE), ("main.js", MAIN), ("test/main.test.js", TESTS)],
        );
        let (r, text) = FakeBuilder::new("own-sites-call").run(&["test", &s.path().to_string_lossy()]);
        assert!(r.is_ok() && text.contains("2 passed, 0 failed"), "{text}");
    }

    #[test]
    fn a_rule_at_a_site_of_the_mods_own_changes_it_where_the_game_reaches_it() {
        const SITES: &str = "format = 1\n[[site]]\nname = \"linkModel\"\ndoc = \"d\"\nat = \"entry\"\n\
                             signature = \"d503201f\"\nshape = \"event\"\nthread = \"worker\"\n\
                             args = [\"w1:u32:model\", \"s0:f32:time\"]\n";
        const RULES: &str = "format = 1\n[[rule]]\nsite = \"linkModel\"\nwhen = { arg = \"model\", eq = 3 }\n\
                             set = \"model\"\nby = 7\n[[rule]]\nsite = \"linkModel\"\n\
                             when = { arg = \"model\", eq = 5 }\nscale = \"time\"\nby = 0.25\n";
        const TESTS: &str = r#"
export default {
  "the rule changes the argument on the thread that reached the site": async (game, assert) => {
    await game.frames(1);
    assert.deepEqual(game.sites.reach("linkModel", { model: 3, time: 1 }), { answer: false, args: { model: 7, time: 1 } });
    assert.deepEqual(game.sites.reach("linkModel", { model: 4, time: 1 }), { answer: false, args: null });
    // (a float comes back as the number it is, as a mod's test reads it)
    assert.deepEqual(game.sites.reach("linkModel", { model: 5, time: 2 }), { answer: false, args: { model: 5, time: 0.5 } });
  },
};
"#;
        let s = crate::lint::test_mod(
            "own-sites-rules",
            json!({"permissions": ["hooks.unsafe"]}),
            &[
                ("sites.toml", SITES),
                ("rules.toml", RULES),
                ("main.js", "import log from \"longshot/log\";\nlog.info(\"up\");\n"),
                ("test/main.test.js", TESTS),
            ],
        );
        let (r, text) = FakeBuilder::new("own-sites-rules").run(&["test", &s.path().to_string_lossy()]);
        assert!(r.is_ok() && text.contains("1 passed, 0 failed"), "{text}");
    }
}
