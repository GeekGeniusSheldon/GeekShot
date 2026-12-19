//! `profile.json`'s `"mods"` list as the game's channel may change it (`set_mods`): the order of its entries, each one's
//! `on` and its `granted` (the player's yes to a permission in the Mods tab: profile.json is the builder's to write, the
//! confined game reads it alone), with its `unasked` and `takenBack` (#4048: what the game gave without asking, kept
//! apart from `granted` so that an older Longshot never reads it as the player's yes, and which only a mod of low-risk
//! permissions with no way off the PC holds, so it grants nothing a prompt would ask for; and what the player took
//! back). Never a permission of the unsafe tier
//! ([`UNSAFE_TIER`], the trust file's), another key, or what trust has accepted (a mod's network is held to the trust
//! file's `"net"`, which only the builder's own window confirms): the entries that are there are kept whole but for `on`, whatever the request carries. A mod that is not in
//! the profile can't be added here (adding one is an install), but for one the caller takes ([`set_mods_adding`]: the
//! builder's built-in mods, whose entry their first switch writes, and whose switch it checks each time).

use crate::Profile;
use crate::file::{json_string, members};
use serde_json::value::RawValue;

/// The permissions whose grant is the trust file's alone (api::loader::trust::UNSAFE): never set through `set_mods`.
pub const UNSAFE_TIER: [&str; 6] = ["memory.read", "memory.write", "hooks.unsafe", "hooks.call", "native", "exefs"];

/// Why a change was refused: a stable `code` (`bad_args`, `not_found`) and the sentence.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ModsError {
    /// Stable id.
    pub code: &'static str,
    /// Why.
    pub text: String,
}

fn refused(code: &'static str, text: impl Into<String>) -> ModsError {
    ModsError { code, text: text.into() }
}

/// An entry's lists as a request sets them: each key given (`granted`, `unasked`, `takenBack`) with its text, `None` to
/// take the key out.
type Lists<'a> = Vec<(&'a str, Option<String>)>;

/// `incoming` (a JSON array of objects, each a string `id` and a boolean `on`; every other key ignored) applied to the
/// profile's `"mods"`: its entries in `incoming`'s order, each its existing entry with `on` set, and the lists given
/// ([`Lists`]: `granted`, `unasked`, `takenBack`; an empty `unasked` or `takenBack` takes its key out). An existing entry
/// `incoming` leaves out stays as it was, after the others; a built-in mod's (`system/`) with the built-in mods' at the
/// top of the list, where their order is counted (a first switch the game sent before the builder wrote another).
///
/// # Errors
/// `bad_args` for anything that is not that shape (or an id twice), `not_found` for an id the profile does not have.
pub fn set_mods(profile: &mut Profile, incoming: &serde_json::Value) -> Result<(), ModsError> {
    set_mods_adding(profile, incoming, &|id, _, entry| match entry {
        true => Ok(()),
        false => Err(refused("not_found", format!("{id} is not a mod of this profile"))),
    })
}

/// [`set_mods`], where each `system/` mod's switch that changes (or has no entry yet) is asked of `check` (its id, its
/// switch, and whether the profile has an entry for it): one it takes (`Ok`) is switched, and a mod with no entry gets one, `{"id", "on"}` and the lists
/// given, in its place in `incoming`'s order; its refusal is the request's. Any other mod the profile does not have is
/// refused (`not_found`). The builder's: a built-in mod has no entry until its first switch, and a required one stays on
/// whether it has one or not.
///
/// # Errors
/// As [`set_mods`]'s, and `check`'s refusal.
pub fn set_mods_adding(
    profile: &mut Profile,
    incoming: &serde_json::Value,
    check: &dyn Fn(&str, bool, bool) -> Result<(), ModsError>,
) -> Result<(), ModsError> {
    let list = incoming.as_array().ok_or_else(|| refused("bad_args", "mods is a list"))?;
    let mut wanted: Vec<(&str, bool, Lists<'static>)> = Vec::new();
    for entry in list {
        let id = entry.get("id").and_then(|v| v.as_str());
        let on = entry.get("on").and_then(|v| v.as_bool());
        let (Some(id), Some(on)) = (id, on) else {
            return Err(refused("bad_args", "each mod is an object with a text id and a true or false on"));
        };
        if wanted.iter().any(|(w, _, _)| *w == id) {
            return Err(refused("bad_args", format!("{id} is in the list twice")));
        }
        // (each list given set, an empty unasked or takenBack taking its key out; one not given left as it is)
        let mut lists = Vec::new();
        for key in ["granted", "unasked", "takenBack"] {
            if let Some(g) = entry.get(key) {
                let text = granted_text(id, g)?;
                lists.push((key, (key == "granted" || text != "[]").then_some(text)));
            }
        }
        wanted.push((id, on, lists));
    }
    // (the entries now: each one's text, its id when it has one)
    let have: Vec<Box<RawValue>> = match profile.raw("mods") {
        Some(raw) => {
            serde_json::from_str(raw.get()).map_err(|_| refused("bad_args", "the profile's mods are no list"))?
        }
        None => Vec::new(),
    };
    let id_of = |e: &RawValue| -> Option<String> {
        let m = members(e.get()).ok()?;
        let (_, v) = m.iter().find(|(k, _)| k == "id")?;
        serde_json::from_str::<String>(v.get()).ok()
    };
    let ids: Vec<Option<String>> = have.iter().map(|e| id_of(e)).collect();
    let mut out: Vec<String> = Vec::new();
    let mut used = vec![false; have.len()];
    for (id, on, granted) in &wanted {
        let at = ids.iter().position(|h| h.as_deref() == Some(id));
        let mut m = if let Some(at) = at {
            used[at] = true;
            members(have[at].get()).map_err(|_| refused("bad_args", format!("{id}'s entry is no object")))?
        } else {
            if !id.starts_with("system/") {
                return Err(refused("not_found", format!("{id} is not a mod of this profile")));
            }
            let id = RawValue::from_string(json_string(id)).map_err(|e| refused("bad_args", e.to_string()))?;
            vec![("id".into(), id)]
        };
        let flag = RawValue::from_string(on.to_string()).map_err(|e| refused("bad_args", e.to_string()))?;
        let same = m.iter().find(|(k, _)| k == "on").map(|(_, v)| v.get() == flag.get());
        // (a built-in mod's switch that changes, or its entry written: asked; one left as it was passes, as modtool's
        // `switch_allowed` lets it, so a required mod's old entry that says off never blocks the rest of the request)
        if id.starts_with("system/") && same != Some(true) {
            check(id, *on, at.is_some())?;
        }
        // (a switch the player changed: no longer a mod only written down as copied in, `modtool::record_mods`)
        if same.map_or(!*on, |s| !s) {
            m.retain(|(k, _)| k != "copied");
        }
        match m.iter_mut().find(|(k, _)| k == "on") {
            Some((_, v)) => *v = flag,
            None => m.push(("on".into(), flag)),
        }
        for (key, list) in granted {
            let Some(g) = list else {
                m.retain(|(k, _)| k != *key);
                continue;
            };
            let g = RawValue::from_string(g.clone()).map_err(|e| refused("bad_args", e.to_string()))?;
            match m.iter_mut().find(|(k, _)| k == *key) {
                Some((_, v)) => *v = g,
                None => m.push(((*key).into(), g)),
            }
        }
        out.push(object_text(&m));
    }
    // (the entries left out, as they were: a built-in mod's after the built-in mods' at the top, the others at the end)
    let top = wanted.iter().take_while(|(id, _, _)| id.starts_with("system/")).count();
    let (built_in, rest): (Vec<_>, Vec<_>) = (0..have.len())
        .filter(|&at| !used[at])
        .partition(|&at| ids[at].as_deref().is_some_and(|i| i.starts_with("system/")));
    out.splice(top..top, built_in.iter().map(|&at| have[at].get().to_string()));
    out.extend(rest.iter().map(|&at| have[at].get().to_string()));
    let text = format!("[{}]", out.join(", "));
    profile.put("mods", RawValue::from_string(text).map_err(|e| refused("bad_args", e.to_string()))?);
    Ok(())
}

/// An entry's `granted` as the profile keeps it: an array of permission names, each plain text once, none of the
/// unsafe tier.
fn granted_text(id: &str, g: &serde_json::Value) -> Result<String, ModsError> {
    let items = g.as_array().ok_or_else(|| refused("bad_args", format!("{id}'s granted is a list")))?;
    let mut names: Vec<&str> = Vec::new();
    for n in items {
        let Some(n) = n.as_str().filter(|n| {
            !n.is_empty() && n.len() <= 300 && n.bytes().all(|c| c >= 0x20 && c != b'"' && c != b'\\' && c != 0x7f)
        }) else {
            return Err(refused("bad_args", format!("{id}'s granted holds a name that is not one")));
        };
        if UNSAFE_TIER.contains(&n) {
            return Err(refused("refused", format!("{id}: {n} is the trust file's to grant, never the game's")));
        }
        if !names.contains(&n) {
            names.push(n);
        }
    }
    Ok(format!("[{}]", names.iter().map(|n| json_string(n)).collect::<Vec<_>>().join(", ")))
}

fn object_text(m: &[(String, Box<RawValue>)]) -> String {
    let parts: Vec<String> = m.iter().map(|(k, v)| format!("{}: {}", json_string(k), v.get())).collect();
    format!("{{{}}}", parts.join(", "))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn ana() -> Profile {
        Profile::parse(
            r#"{"v":1,"mods":[{"id":"a","on":true,"granted":["network"],"x":{"k":1}},{"id":"b","on":false},{"id":"c","on":true}]}"#,
        )
        .unwrap()
    }

    fn mods_of(p: &Profile) -> serde_json::Value {
        serde_json::from_str(p.raw("mods").unwrap().get()).unwrap()
    }

    #[test]
    fn the_order_and_on_change_and_nothing_else() {
        let mut p = ana();
        // (a request with other keys: only on and granted taken)
        set_mods(
            &mut p,
            &json!([{"id":"b","on":true,"granted":["save.read"]}, {"id":"a","on":false,"x":0,"trust":true}]),
        )
        .unwrap();
        assert_eq!(
            mods_of(&p),
            json!([
                {"id":"b","on":true,"granted":["save.read"]},
                {"id":"a","on":false,"granted":["network"],"x":{"k":1}},
                {"id":"c","on":true}
            ]),
            "b first, on and granted; a second and off with its own granted; c, left out, stays last as it was"
        );
        // (the keys of an entry stay in their order)
        assert!(
            p.raw("mods").unwrap().get().contains(r#"{"id": "a", "on": false, "granted": ["network"], "x": {"k":1}}"#)
        );
        // (never the unsafe tier: the trust file's alone)
        let before = p.clone();
        assert_eq!(
            set_mods(&mut p, &json!([{"id":"a","on":true,"granted":["memory.write"]}])).unwrap_err().code,
            "refused"
        );
        assert_eq!(set_mods(&mut p, &json!([{"id":"a","on":true,"granted":["a\"b"]}])).unwrap_err().code, "bad_args");
        assert_eq!(p, before);
    }

    #[test]
    fn the_unasked_and_taken_back_lists_are_set_and_an_empty_one_taken_out() {
        let mut p = ana();
        set_mods(
            &mut p,
            &json!([{"id":"a","on":true,"granted":["state.read"],"unasked":["state.read"],"takenBack":["ui.hud"]}]),
        )
        .unwrap();
        assert_eq!(
            mods_of(&p)[0],
            json!({"id":"a","on":true,"granted":["state.read"],"x":{"k":1},"unasked":["state.read"],"takenBack":["ui.hud"]})
        );
        // (the player's yes now: unasked empty, its key out; takenBack not given, kept)
        set_mods(&mut p, &json!([{"id":"a","on":true,"granted":["state.read"],"unasked":[]}])).unwrap();
        assert_eq!(
            mods_of(&p)[0],
            json!({"id":"a","on":true,"granted":["state.read"],"x":{"k":1},"takenBack":["ui.hud"]})
        );
        // (given without asking alone: no granted written, an older Longshot sees no yes)
        set_mods(&mut p, &json!([{"id":"b","on":true,"unasked":["state.read"],"takenBack":[]}])).unwrap();
        assert_eq!(mods_of(&p)[0], json!({"id":"b","on":true,"unasked":["state.read"]}));
        let before = p.clone();
        assert_eq!(set_mods(&mut p, &json!([{"id":"a","on":true,"unasked":"x"}])).unwrap_err().code, "bad_args");
        assert_eq!(p, before);
    }

    /// A built-in mod the profile does not have that the caller takes (its first switch) gets an entry in its place in
    /// the order; one it refuses is the request's refusal, and changes nothing, with an entry or without (a required one
    /// switched off). An entry a request leaves out keeps its place among the built-in mods' at the top.
    #[test]
    fn a_built_in_mod_the_caller_takes_gets_an_entry_and_its_switch_is_checked_each_time() {
        let mut p = ana();
        // (as the builder's: a required one off refused, a built-in mod of this build taken, an entry it does not know
        // switched as any entry is)
        let check = |id: &str, on: bool, entry: bool| match id {
            "system/menu" if !on => Err(refused("system_required", format!("{id} stays on"))),
            "system/glow" | "system/fov" | "system/menu" => Ok(()),
            _ if entry => Ok(()),
            _ => Err(refused("not_found", format!("{id}: no"))),
        };
        set_mods_adding(&mut p, &json!([{"id":"system/glow","on":false},{"id":"a","on":true}]), &check).unwrap();
        let mods = mods_of(&p);
        assert_eq!(mods[0], json!({"id":"system/glow","on":false}));
        assert_eq!(mods[1]["id"], "a");
        // (a required one: its entry written on, then never off)
        set_mods_adding(&mut p, &json!([{"id":"system/menu","on":true},{"id":"system/glow","on":false}]), &check)
            .unwrap();
        let before = p.clone();
        let r = set_mods_adding(&mut p, &json!([{"id":"system/menu","on":false},{"id":"a","on":true}]), &check);
        assert_eq!(r.unwrap_err().code, "system_required");
        assert_eq!(p, before);
        // (a first switch sent before the builder wrote another: the one left out stays with the built-in mods)
        set_mods_adding(&mut p, &json!([{"id":"system/fov","on":false},{"id":"a","on":true}]), &check).unwrap();
        let ids: Vec<String> =
            mods_of(&p).as_array().unwrap().iter().map(|m| m["id"].as_str().unwrap().to_owned()).collect();
        assert_eq!(ids, ["system/fov", "system/menu", "system/glow", "a", "b", "c"]);
        // (set_mods takes none, and any other mod the profile does not have stays refused)
        assert_eq!(set_mods(&mut p, &json!([{"id":"system/other","on":false}])).unwrap_err().code, "not_found");
        let r = set_mods_adding(&mut p, &json!([{"id":"zzz","on":true}]), &|_, _, _| Ok(()));
        assert_eq!(r.unwrap_err().code, "not_found");
        // (a required mod's old entry that says off, sent as it is, and an entry this build does not know, switched:
        // both pass, the rest of the request with them)
        let mut p = Profile::parse(
            r#"{"v":1,"mods":[{"id":"system/menu","on":false},{"id":"system/gone","on":true},{"id":"a","on":true}]}"#,
        )
        .unwrap();
        let r = json!([{"id":"system/menu","on":false},{"id":"system/gone","on":false},{"id":"a","on":false}]);
        set_mods_adding(&mut p, &r, &check).unwrap();
        assert_eq!(mods_of(&p), r);
    }

    #[test]
    fn an_unknown_mod_and_a_bad_list_are_refused_and_change_nothing() {
        let mut p = ana();
        let before = p.clone();
        for (bad, code) in [
            (json!([{"id":"zzz","on":true}]), "not_found"),
            (json!({"id":"a"}), "bad_args"),
            (json!([{"id":"a"}]), "bad_args"),
            (json!([{"id":1,"on":true}]), "bad_args"),
            (json!([{"id":"a","on":"yes"}]), "bad_args"),
            (json!([{"id":"a","on":true},{"id":"a","on":false}]), "bad_args"),
        ] {
            assert_eq!(set_mods(&mut p, &bad).unwrap_err().code, code, "{bad}");
            assert_eq!(p, before);
        }
    }
}
