//! A profile's `trust.json`: what the player said yes to that would let a mod's code run as the player, kept where the
//! confined game cannot write it (`docs/dev/reference/sandbox.md#the-trust-file`). The profile's folder has the only
//! one ([`path`]).
//!
//! ```json
//! { "mods": [ { "id": "<the mod's id>", "accepted": "sha256:<64 hex>", "granted": ["memory.write"] }, ... ] }
//! ```
//!
//! `"accepted"` is the hash of the mod's code the player accepted, `"granted"` the permissions of the unsafe tier
//! the player granted it ([`UNSAFE`]), and `"net"` the network permissions (`net:*`, `net.lan`, `net:<origin>`) the
//! player confirmed in the builder's own window ([`is_net`]): a mod's network is held to them, whatever the game says. `profile.json`, which the confined game writes, keeps the order, the switches
//! and the other grants; an `"accepted"` or an unsafe `"granted"` there counts for nothing. Its shape is the list's
//! ([`ModsList`]) without the switches. Written in place (never a new file moved over it), so the sandbox's read rule,
//! made on the file at the start, holds for the whole run.
//!
//! A confined game cannot write the file: it asks the builder (its channel's `trust`, build_driver::game_ops,
//! `docs/dev/reference/sandbox.md`), which keeps only a change that narrows the file, a grant taken back ([`record`]).

use strict_json::{Kind, Rules};

use super::list::{ListError, ListMod, ModsList};

/// The trust file's name, in the profile's folder (`profile_mods::TRUST`).
pub const FILE: &str = "trust.json";

/// The permissions whose grant the trust file keeps: the unsafe tier's that a player's mod may hold. (`native` stays,
/// so an old file's grant of it stays where it is; it grants nothing now.)
pub const UNSAFE: [&str; 5] = ["memory.read", "memory.write", "hooks.unsafe", "native", "exefs"];

/// Why an edit of the trust file is refused. Its code is stable.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum TrustError {
    /// The id is not one the file may name.
    #[error("not a mod's id")]
    Id,
    /// The value is not one the key takes.
    #[error("the value is not one the key takes")]
    Value,
    /// The file's text is not a list.
    #[error("{0}")]
    NotAList(#[from] ListError),
}

impl TrustError {
    /// The stable code: 1 the id, 2 the value, 3 the file.
    #[must_use]
    pub fn code(&self) -> u16 {
        match self {
            TrustError::Id => 1,
            TrustError::Value => 2,
            TrustError::NotAList(_) => 3,
        }
    }
}

/// The trust file of the profile in `profile` (the folder `LONGSHOT_PROFILE` names): its `trust.json`, the only one.
#[must_use]
pub fn path(profile: &std::path::Path) -> std::path::PathBuf {
    profile.join(FILE)
}

/// Whether a permission's grant is the trust file's.
#[must_use]
pub fn is_unsafe(permission: &str) -> bool {
    UNSAFE.contains(&permission)
}

/// Whether a permission is a network one the player confirms in the builder's window (`"net"`): `net:*`, `net.lan`
/// or `net:<origin>`.
#[must_use]
pub fn is_net(permission: &str) -> bool {
    permission == "net.lan" || permission.strip_prefix("net:").is_some_and(|o| !o.is_empty())
}

/// The network permissions the trust file's text says the player confirmed for `id` (its `"net"`; none when the file
/// is not a list or does not name it).
#[must_use]
pub fn net_confirmed(text: Option<&[u8]>, id: &str) -> Vec<String> {
    let Some(list) = text.filter(|t| !t.is_empty()).and_then(|t| ModsList::parse(t).ok()) else { return Vec::new() };
    list.entry(id).and_then(|e| e.raw("net")).map(names).unwrap_or_default().into_iter().filter(|n| is_net(n)).collect()
}

/// A mod's id the file may name: UTF-8 text of 1 to 600 bytes, no control character.
#[must_use]
pub fn id_ok(id: &str) -> bool {
    !id.is_empty() && id.len() <= 600 && !id.bytes().any(|c| c < 0x20 || c == 0x7f)
}

/// Whether `value` is one `key` takes: `"accepted"` `sha256:` and 64 lower-case hex digits; `"granted"` a JSON array
/// of names of [`UNSAFE`], each at most once (`[]` none).
#[must_use]
pub fn value_ok(key: &str, value: &str) -> bool {
    match key {
        "accepted" => {
            value.len() == 71
                && value.starts_with("sha256:")
                && value[7..].bytes().all(|c| c.is_ascii_digit() || (b'a'..=b'f').contains(&c))
        }
        "granted" | "net" => {
            let Ok(v) = strict_json::parse(value, Rules::MANIFEST) else { return false };
            let Kind::Array(items) = &v.kind else { return false };
            let mut seen = Vec::new();
            let fits = |s: &str| if key == "net" { is_net(s) && !s.contains(['"', '\\']) } else { is_unsafe(s) };
            items.iter().all(|e| match e.as_str() {
                Some(s) if fits(s) && !seen.contains(&s) => {
                    seen.push(s);
                    true
                }
                _ => false,
            })
        }
        _ => false,
    }
}

/// The file's text (`None` or empty: none yet) with `id`'s `key` set to `value` (`"accepted"`: the hash, written as
/// a JSON string; `"granted"`: the JSON array as it is), as the new text.
pub fn edit(text: Option<&[u8]>, id: &str, key: &str, value: &str) -> Result<String, TrustError> {
    if !id_ok(id) {
        return Err(TrustError::Id);
    }
    if !value_ok(key, value) {
        return Err(TrustError::Value);
    }
    let mut list = match text {
        Some(t) if !t.is_empty() => ModsList::parse(t)?,
        _ => ModsList::default(),
    };
    // (an id twice: its first entry counts)
    if list.entry(id).is_none() {
        list.mods.push(ListMod::new(id, true));
    }
    let e = list.entry_mut(id).expect("the entry was just made");
    if key == "accepted" {
        e.set_string(key, value);
    } else {
        e.set_raw(key, value);
    }
    Ok(list.write_trust())
}

/// Two `"granted"` arrays as one (JSON text each, `None` none): `listed`'s names that are not the trust file's
/// (`profile.json`'s), then `trusted`'s that are, each once. A name that is not plain (a quote, a backslash, a control
/// character) is left out. `None` when both are `None`.
#[must_use]
pub fn granted(listed: Option<&str>, trusted: Option<&str>) -> Option<String> {
    if listed.is_none() && trusted.is_none() {
        return None;
    }
    let mut names: Vec<String> = Vec::new();
    for (json, want) in [(listed, false), (trusted, true)] {
        let Some(Ok(v)) = json.map(|j| strict_json::parse(j, Rules::LIST)) else { continue };
        let Kind::Array(items) = v.kind else { continue };
        for e in &items {
            let Some(s) = e.as_str() else { continue };
            let plain = !s.is_empty() && s.bytes().all(|c| c >= 0x20 && c != b'"' && c != b'\\' && c != 0x7f);
            if is_unsafe(s) != want || !plain || s.len() + 2 >= 1024 || names.iter().any(|n| n == s) {
                continue;
            }
            names.push(s.to_owned());
        }
    }
    let quoted: Vec<String> = names.iter().map(|n| format!("\"{n}\"")).collect();
    Some(format!("[{}]", quoted.join(",")))
}

/// The names of a `"granted"` JSON array (non-strings and anything not an array: none).
#[must_use]
pub fn names(json: &str) -> Vec<String> {
    match strict_json::parse(json, Rules::LIST) {
        Ok(v) => match v.kind {
            Kind::Array(items) => items.iter().filter_map(|e| e.as_str().map(str::to_owned)).collect(),
            _ => Vec::new(),
        },
        Err(_) => Vec::new(),
    }
}

/// The records the builder keeps for a confined game in a run, at most.
pub const RECORDS_MAX: usize = 256;

/// Why the builder refuses a confined game's change of the trust file. Its code is stable.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum RecordError {
    /// The request is not three strings, each ended by its 0, with nothing after them.
    #[error("not three strings")]
    Frame,
    /// The id is not one the file may name.
    #[error("not a mod's id")]
    Id,
    /// The key and value are not ones the file takes.
    #[error("not a key and value the trust file takes")]
    Value,
    /// The change would widen what the file holds: code accepted, or an unsafe permission granted.
    #[error(
        "{id}: {key} refused: a confined game takes a grant back, and never accepts code or grants the unsafe tier \
         (the launcher, or a start the sandbox does not confine, keeps those)"
    )]
    Widens {
        /// The mod's id.
        id: String,
        /// The key the game asked to change.
        key: String,
    },
    /// The file's text is not a list (it is left as it is).
    #[error("{0}")]
    NotAList(#[from] ListError),
}

impl RecordError {
    /// The stable code: 1 the frame, 2 the id, 3 the value, 4 a widening, 5 the file.
    #[must_use]
    pub fn code(&self) -> u16 {
        match self {
            RecordError::Frame => 1,
            RecordError::Id => 2,
            RecordError::Value => 3,
            RecordError::Widens { .. } => 4,
            RecordError::NotAList(_) => 5,
        }
    }
}

/// A trust request (`"<id>\0<key>\0<value>\0"`) made of its three strings.
#[must_use]
pub fn request(id: &str, key: &str, value: &str) -> Vec<u8> {
    let mut out = Vec::with_capacity(id.len() + key.len() + value.len() + 3);
    for part in [id, key, value] {
        out.extend_from_slice(part.as_bytes());
        out.push(0);
    }
    out
}

/// A trust request split into its id, key and value: three UTF-8 strings, each ended by its 0, nothing after.
pub fn request_parts(payload: &[u8]) -> Result<(&str, &str, &str), RecordError> {
    let body = payload.strip_suffix(&[0u8]).ok_or(RecordError::Frame)?;
    let mut parts = body.split(|&b| b == 0).map(core::str::from_utf8);
    match (parts.next(), parts.next(), parts.next(), parts.next()) {
        (Some(Ok(id)), Some(Ok(key)), Some(Ok(value)), None) => Ok((id, key, value)),
        _ => Err(RecordError::Frame),
    }
}

/// Whether setting `id`'s `key` to `value` in the file's text (`None` or empty: none yet) only narrows what it holds:
/// `"accepted"` the hash it has already; `"granted"` names it grants `id` already, each. Anything else widens it, and
/// so does any change of a file that is not a list.
#[must_use]
pub fn narrows(text: Option<&[u8]>, id: &str, key: &str, value: &str) -> bool {
    let list = match text {
        Some(t) if !t.is_empty() => match ModsList::parse(t) {
            Ok(l) => l,
            Err(_) => return false,
        },
        _ => ModsList::default(),
    };
    // (an id twice: its first entry counts, as `edit` edits it)
    let entry = list.entry(id);
    match key {
        "accepted" => entry.and_then(|e| e.string("accepted")).flatten().is_some_and(|had| had == value),
        "granted" | "net" => {
            let had = entry.and_then(|e| e.raw(key)).map(names).unwrap_or_default();
            matches!(strict_json::parse(value, Rules::LIST).map(|v| v.kind), Ok(Kind::Array(_)))
                && names(value).iter().all(|w| had.contains(w))
        }
        _ => false,
    }
}

/// A confined game's request to the builder (`payload`, as [`request`] makes it) against the trust file's text
/// (`None` or empty: none yet): the id, the key, and the file's new text when the change only narrows what it holds
/// (a grant taken back). The game may have been taken over, so it never accepts code or grants the unsafe tier for a
/// later start: those the launcher writes, or a start the sandbox does not confine.
pub fn record(text: Option<&[u8]>, payload: &[u8]) -> Result<(String, String, String), RecordError> {
    let (id, key, value) = request_parts(payload)?;
    if !id_ok(id) {
        return Err(RecordError::Id);
    }
    if !value_ok(key, value) {
        return Err(RecordError::Value);
    }
    if !narrows(text, id, key, value) {
        return Err(RecordError::Widens { id: id.to_owned(), key: key.to_owned() });
    }
    let out = edit(text, id, key, value).map_err(|e| match e {
        TrustError::Id => RecordError::Id,
        TrustError::Value => RecordError::Value,
        TrustError::NotAList(l) => RecordError::NotAList(l),
    })?;
    Ok((id.to_owned(), key.to_owned(), out))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// `"net"`: the network permissions the player confirmed; the game may only take one back.
    #[test]
    fn the_net_confirmations_are_kept_and_only_narrowed_by_the_game() {
        assert!(value_ok("net", r#"["net:*","net.lan","net:https://a.example.org"]"#));
        for bad in [r#"["memory.write"]"#, r#"["net:"]"#, r#"["net.lan","net.lan"]"#, "3"] {
            assert!(!value_ok("net", bad), "{bad}");
        }
        let file = edit(None, "mooki/x", "net", r#"["net:*","net.lan"]"#).unwrap();
        assert_eq!(net_confirmed(Some(file.as_bytes()), "mooki/x"), vec!["net:*".to_owned(), "net.lan".to_owned()]);
        assert!(net_confirmed(Some(file.as_bytes()), "mooki/y").is_empty());
        let (_, _, out) = record(Some(file.as_bytes()), &request("mooki/x", "net", r#"["net.lan"]"#)).unwrap();
        assert_eq!(net_confirmed(Some(out.as_bytes()), "mooki/x"), vec!["net.lan".to_owned()]);
        assert!(record(Some(file.as_bytes()), &request("mooki/x", "net", r#"["net:https://b.example.org"]"#)).is_err());
        assert!(record(None, &request("mooki/z", "net", r#"["net:*"]"#)).is_err(), "never a confirmation of its own");
    }

    #[test]
    fn the_builder_keeps_a_narrowing_and_nothing_else() {
        let hash = format!("sha256:{}", "b".repeat(64));
        let file = edit(None, "mooki/x", "granted", "[\"memory.read\",\"memory.write\"]").unwrap();
        let file = edit(Some(file.as_bytes()), "mooki/x", "accepted", &hash).unwrap();
        let t = Some(file.as_bytes());
        // (a grant taken back: kept)
        let (id, key, out) = record(t, &request("mooki/x", "granted", "[\"memory.read\"]")).unwrap();
        assert_eq!((id.as_str(), key.as_str()), ("mooki/x", "granted"));
        let kept = ModsList::parse(out.as_bytes()).unwrap();
        assert_eq!(kept.entry("mooki/x").unwrap().raw("granted"), Some("[\"memory.read\"]"));
        assert!(record(t, &request("mooki/x", "granted", "[]")).is_ok(), "every grant taken back");
        assert!(record(t, &request("mooki/x", "accepted", &hash)).is_ok(), "the hash it holds already");
        // (a widening: refused)
        let other = format!("sha256:{}", "c".repeat(64));
        assert_eq!(record(t, &request("mooki/x", "accepted", &other)).unwrap_err().code(), 4);
        assert_eq!(record(t, &request("mooki/x", "granted", "[\"hooks.unsafe\"]")).unwrap_err().code(), 4);
        assert_eq!(record(None, &request("mooki/new", "granted", "[\"memory.read\"]")).unwrap_err().code(), 4);
        assert_eq!(record(None, &request("mooki/new", "accepted", &hash)).unwrap_err().code(), 4);
        assert_eq!(record(Some(b"not json".as_slice()), &request("mooki/x", "granted", "[]")).unwrap_err().code(), 4);
        // (a request that is not one)
        assert_eq!(record(t, b"mooki/x\0granted\0[]").unwrap_err(), RecordError::Frame);
        assert_eq!(record(t, b"mooki/x\0granted\0[]\0more\0").unwrap_err(), RecordError::Frame);
        assert_eq!(record(t, &request("mooki/x", "enabled", "true")).unwrap_err(), RecordError::Value);
        assert_eq!(record(t, &request("mooki/x", "granted", "[\"storage\"]")).unwrap_err(), RecordError::Value);
        assert_eq!(record(t, &request("", "granted", "[]")).unwrap_err(), RecordError::Id);
    }

    #[test]
    fn its_place() {
        let p = std::path::Path::new("/p/ana");
        assert_eq!(path(p), p.join("trust.json"));
        #[cfg(feature = "runtime")]
        assert_eq!(FILE, profile_mods::TRUST, "the profile's trust file is the game's rule's");
    }

    #[test]
    fn edits_keep_the_file_and_check_the_value() {
        let hash = format!("sha256:{}", "a".repeat(64));
        let one = edit(None, "a/b", "accepted", &hash).unwrap();
        let two = edit(Some(one.as_bytes()), "a/b", "granted", "[\"memory.read\"]").unwrap();
        let l = ModsList::parse(two.as_bytes()).unwrap();
        assert_eq!(l.mods.len(), 1);
        assert_eq!(l.mods[0].raw("granted"), Some("[\"memory.read\"]"));
        assert_eq!(edit(None, "a/b", "granted", "[\"state.read\"]"), Err(TrustError::Value));
        assert_eq!(edit(None, "a/b", "granted", "[\"memory.read\",\"memory.read\"]"), Err(TrustError::Value));
        assert_eq!(edit(None, "", "accepted", &hash), Err(TrustError::Id));
    }

    #[test]
    fn granted_lists_join() {
        let g = granted(Some("[\"storage\",\"memory.read\"]"), Some("[\"memory.write\",\"storage\"]"));
        assert_eq!(g.as_deref(), Some("[\"storage\",\"memory.write\"]"));
        assert_eq!(granted(None, None), None);
        assert_eq!(granted(Some("[]"), None).as_deref(), Some("[]"));
    }
}
