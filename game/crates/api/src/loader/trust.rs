//! A profile's `trust.json`: what the player said yes to that would let a mod's code run as the player, kept where the
//! confined game cannot write it (`docs/dev/reference/sandbox.md#the-trust-file`). The profile's folder has the only
//! one ([`path`]).
//!
//! ```json
//! { "mods": [ { "id": "<the mod's id>", "from": "content:sha256:<64 hex>", "accepted": "sha256:<64 hex>",
//!               "granted": ["memory.write"] }, ... ] }
//! ```
//!
//! `"from"` binds the entry to the copy of the mod the player said yes to ([`entry`]): a mod from the mod store by its
//! store record's source and its id (`code_mods::from_source`), a folder or package added by hand by its content, its
//! `mod.toml`, scripts and `sites.toml` (`code_mods::from_content`). Every writer computes it from its own reading of the
//! mod, the builder never from the game's word. An entry whose `"from"` is not the loaded copy's, or that has none,
//! counts for nothing, and a yes for the new copy starts the entry again: a mod removed and another installed with its
//! id, or one whose source or scripts changed, is asked again.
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

use super::list::{LIST_MAX, ListError, ListMod, ModsList};

/// The trust file's name, in the profile's folder (`profile_mods::TRUST`).
pub const FILE: &str = "trust.json";

/// The key binding an entry to the copy of the mod the player said yes to (`code_mods::FROM`).
pub const FROM: &str = "from";

/// Whether `value` is a `"from"` `code_mods` makes (`code_mods::from_ok`): `source:sha256:` or `content:sha256:` and
/// 64 lower-case hex digits.
#[must_use]
pub fn from_ok(value: &str) -> bool {
    let hex = value.strip_prefix("source:sha256:").or_else(|| value.strip_prefix("content:sha256:"));
    hex.is_some_and(|h| h.len() == 64 && h.bytes().all(|c| c.is_ascii_digit() || (b'a'..=b'f').contains(&c)))
}

/// The permissions whose grant the trust file keeps: the unsafe tier's that a player's mod may hold. (`native` stays,
/// so an old file's grant of it stays where it is; it grants nothing now.)
pub const UNSAFE: [&str; 6] = ["memory.read", "memory.write", "hooks.unsafe", "hooks.call", "native", "exefs"];

/// Why an edit of the trust file is refused. Its code is stable.
#[derive(Debug, Clone, PartialEq, Eq, thiserror::Error)]
pub enum TrustError {
    /// The id is not one the file may name.
    #[error("not a mod's id")]
    Id,
    /// The value is not one the key takes.
    #[error("the value is not one the key takes")]
    Value,
    /// The `"from"` is not one `code_mods` makes.
    #[error("not a mod's copy")]
    From,
    /// The file's text is not a list.
    #[error("{0}")]
    NotAList(#[from] ListError),
    /// The change would make the file too large for every reader of it (the game's, the builder's): kept as it was.
    #[error("the trust file would be {0} bytes, and a list must stay under {LIST_MAX}: not changed")]
    TooLarge(usize),
}

impl TrustError {
    /// The stable code: 1 the id, 2 the value, 3 the file, 4 the `"from"`, 5 too large.
    #[must_use]
    pub fn code(&self) -> u16 {
        match self {
            TrustError::Id => 1,
            TrustError::Value => 2,
            TrustError::NotAList(_) => 3,
            TrustError::From => 4,
            TrustError::TooLarge(_) => 5,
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

/// The entry of `id` that counts for its copy whose `"from"` is `from` (`code_mods::from_source`, `from_content`): the
/// first entry of the id, when its `"from"` is `from`. Another copy's entry, or one with no `"from"`, counts for
/// nothing.
#[must_use]
pub fn entry<'a>(list: &'a ModsList, id: &str, from: &str) -> Option<&'a ListMod> {
    list.entry(id).filter(|e| e.string(FROM).flatten().is_some_and(|f| f == from))
}

/// The network permissions the trust file's text says the player confirmed for the copy of `id` whose `"from"` is
/// `from` (its `"net"`; none when the file is not a list or has no entry of that copy).
#[must_use]
pub fn net_confirmed(text: Option<&[u8]>, id: &str, from: &str) -> Vec<String> {
    let Some(list) = text.filter(|t| !t.is_empty()).and_then(|t| ModsList::parse(t).ok()) else { return Vec::new() };
    entry(&list, id, from)
        .and_then(|e| e.raw("net"))
        .map(names)
        .unwrap_or_default()
        .into_iter()
        .filter(|n| is_net(n))
        .collect()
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

/// The file's text (`None` or empty: none yet) with the entry of `id`'s copy `from` ([`entry`]) having `key` set to
/// `value` (`"accepted"`: the hash, written as a JSON string; `"granted"`, `"net"`: the JSON array as it is), as the
/// new text. An entry of the id for another copy, or of none, is started again: what it held is dropped. A new text of
/// [`LIST_MAX`] bytes or more is written compact ([`compact`]: the same list, no whitespace between its tokens), so a
/// change that narrows a compact file just under the limit still fits (unless writing an id or a key again makes it
/// longer: a control character another program wrote as `\n` is written `\u000a`); one too large even so is refused
/// ([`TrustError::TooLarge`]): every reader takes nothing from such a file, so writing it would lose every yes it holds.
pub fn edit(text: Option<&[u8]>, id: &str, from: &str, key: &str, value: &str) -> Result<String, TrustError> {
    if !id_ok(id) {
        return Err(TrustError::Id);
    }
    if !from_ok(from) {
        return Err(TrustError::From);
    }
    if !value_ok(key, value) {
        return Err(TrustError::Value);
    }
    let mut list = match text {
        Some(t) if !t.is_empty() => ModsList::parse(t)?,
        _ => ModsList::default(),
    };
    // (an id twice: its first entry counts; another copy's is made again, holding nothing)
    if list.entry(id).is_none() {
        list.mods.push(ListMod::new(id, true));
    }
    if entry(&list, id, from).is_none() {
        let e = list.entry_mut(id).expect("the entry is there");
        *e = ListMod::new(id, true);
        e.set_string(FROM, from);
    }
    let e = list.entry_mut(id).expect("the entry was just made");
    if key == "accepted" {
        e.set_string(key, value);
    } else {
        e.set_raw(key, value);
    }
    write(&list)
}

/// The list as the trust file's text, as every writer of the file writes it ([`edit`], the mod tools' `Trust::forget`):
/// formatted, compact ([`compact`]) when that would be [`LIST_MAX`] bytes or more, and refused when too large even so
/// ([`TrustError::TooLarge`]), the file then kept as it was.
pub fn write(list: &ModsList) -> Result<String, TrustError> {
    let mut out = list.write_trust();
    if out.len() >= LIST_MAX {
        out = compact(&out);
    }
    if out.len() >= LIST_MAX {
        return Err(TrustError::TooLarge(out.len()));
    }
    Ok(out)
}

/// JSON text `text` with no whitespace between its tokens: the same values, the strings as they were.
#[must_use]
pub fn compact(text: &str) -> String {
    let (mut out, mut string, mut escaped) = (String::with_capacity(text.len()), false, false);
    for c in text.chars() {
        if string {
            // (a string's escaped character is its own, a quote too: only an unescaped quote ends it)
            if escaped {
                escaped = false;
            } else if c == '\\' {
                escaped = true;
            } else if c == '"' {
                string = false;
            }
        } else if c == '"' {
            string = true;
        } else if c.is_whitespace() {
            continue;
        }
        out.push(c);
    }
    out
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
    /// The builder found no copy of the mod in the profile, so no `"from"` to bind the change to.
    #[error("{0}: no copy of it in the profile")]
    NoCopy(String),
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
    /// The change would make the file too large for its readers (it is left as it is).
    #[error("the trust file would be {0} bytes, and a list must stay under {LIST_MAX}: not changed")]
    TooLarge(usize),
    /// The game named the copy the change is for, and the builder finds another in the profile: the mod was replaced
    /// since the game checked it, and the entry is not this change's (it is left as it is).
    #[error("{0}: the copy the change is for is no longer the profile's: not made")]
    Replaced(String),
}

impl RecordError {
    /// The stable code: 1 the frame, 2 the id, 3 the value, 4 a widening, 5 the file, 6 no copy of the mod, 7 too large,
    /// 8 another copy than the one named.
    #[must_use]
    pub fn code(&self) -> u16 {
        match self {
            RecordError::Frame => 1,
            RecordError::Id => 2,
            RecordError::Value => 3,
            RecordError::Widens { .. } => 4,
            RecordError::NotAList(_) => 5,
            RecordError::NoCopy(_) => 6,
            RecordError::TooLarge(_) => 7,
            RecordError::Replaced(_) => 8,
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

/// Whether setting `key` to `value` in the entry of `id`'s copy `from` ([`entry`]) in the file's text (`None` or empty:
/// none yet) only narrows what it holds: `"accepted"` the hash it has already; `"granted"`, `"net"` names it holds
/// already, each. Anything else widens it, and so does any change of a file that is not a list. Another copy's entry
/// holds nothing.
#[must_use]
pub fn narrows(text: Option<&[u8]>, id: &str, from: &str, key: &str, value: &str) -> bool {
    let list = match text {
        Some(t) if !t.is_empty() => match ModsList::parse(t) {
            Ok(l) => l,
            Err(_) => return false,
        },
        _ => ModsList::default(),
    };
    // (an id twice: its first entry counts, as `edit` edits it; only for this copy)
    let entry = entry(&list, id, from);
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
/// later start: those the launcher writes, or a start the sandbox does not confine. `from_of` is the builder's own
/// reading of the profile's copy of a mod (its `"from"`, `None` when it has none): never the game's word. An older
/// game's request, which names no copy ([`record_for`]'s `named` `None`).
pub fn record(
    text: Option<&[u8]>,
    payload: &[u8],
    from_of: &dyn Fn(&str) -> Option<String>,
) -> Result<(String, String, String), RecordError> {
    record_for(text, payload, None, from_of)
}

/// [`record`] for a request that names the copy it is for (`named`, the `"from"` of the copy the game loaded and
/// checked): made only when it is the copy the builder finds itself (`from_of`, read under the profile's edit lock),
/// else [`RecordError::Replaced`] and the file left as it is; no copy found is [`RecordError::NoCopy`], as for a
/// request naming none (the builder may not see a copy the game loads, a development mod's: a change it cannot place
/// is not kept, and the game says so). The game's word only refuses a change: the entry changed is always the
/// builder's copy's.
pub fn record_for(
    text: Option<&[u8]>,
    payload: &[u8],
    named: Option<&str>,
    from_of: &dyn Fn(&str) -> Option<String>,
) -> Result<(String, String, String), RecordError> {
    let (id, key, value) = request_parts(payload)?;
    if !id_ok(id) {
        return Err(RecordError::Id);
    }
    if !value_ok(key, value) {
        return Err(RecordError::Value);
    }
    if named.is_some_and(|n| !from_ok(n)) {
        return Err(RecordError::Value);
    }
    let found = from_of(id);
    if let (Some(n), Some(f)) = (named, found.as_deref())
        && f != n
    {
        return Err(RecordError::Replaced(id.to_owned()));
    }
    let Some(from) = found else { return Err(RecordError::NoCopy(id.to_owned())) };
    if !narrows(text, id, &from, key, value) {
        return Err(RecordError::Widens { id: id.to_owned(), key: key.to_owned() });
    }
    let out = edit(text, id, &from, key, value).map_err(|e| match e {
        TrustError::Id | TrustError::From => RecordError::Id,
        TrustError::Value => RecordError::Value,
        TrustError::NotAList(l) => RecordError::NotAList(l),
        TrustError::TooLarge(n) => RecordError::TooLarge(n),
    })?;
    Ok((id.to_owned(), key.to_owned(), out))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn from(c: char) -> String {
        format!("content:sha256:{}", c.to_string().repeat(64))
    }

    /// A request naming its copy is made only in the entry of that copy, when it is the one the builder finds: another
    /// is `Replaced` (the file left as it is), none `NoCopy`; naming none is an older game's, bound to the builder's
    /// copy.
    #[test]
    fn a_change_named_for_a_replaced_copy_is_not_made() {
        let (old, new) = (from('1'), from('2'));
        let file = edit(None, "mooki/x", &new, "granted", "[\"memory.read\"]").unwrap();
        let t = Some(file.as_bytes());
        let finds_new = |_: &str| Some(from('2'));
        let ask = request("mooki/x", "granted", "[]");
        assert_eq!(record_for(t, &ask, Some(&old), &finds_new).unwrap_err().code(), 8);
        assert_eq!(record_for(t, &ask, Some(&old), &|_| None).unwrap_err().code(), 6, "no copy the builder sees");
        assert_eq!(record_for(t, &ask, Some("content:sha256:12"), &finds_new).unwrap_err(), RecordError::Value);
        assert_eq!(record_for(t, &ask, None, &|_| None).unwrap_err().code(), 6, "no copy, none named");
        // (the copy named is checked after the request's own rules: a widening for it stays a widening)
        let widen = request("mooki/x", "granted", "[\"memory.write\"]");
        assert_eq!(record_for(t, &widen, Some(&new), &finds_new).unwrap_err().code(), 4);
        for named in [Some(new.as_str()), None] {
            let (_, _, out) = record_for(t, &ask, named, &finds_new).unwrap();
            assert!(entry(&ModsList::parse(out.as_bytes()).unwrap(), "mooki/x", &new).is_some(), "{out}");
            assert!(!out.contains("memory.read"), "{out}");
        }
    }

    /// `"net"`: the network permissions the player confirmed; the game may only take one back.
    #[test]
    fn the_net_confirmations_are_kept_and_only_narrowed_by_the_game() {
        let (f, of) = (from('1'), |_: &str| Some(from('1')));
        assert!(value_ok("net", r#"["net:*","net.lan","net:https://a.example.org"]"#));
        for bad in [r#"["memory.write"]"#, r#"["net:"]"#, r#"["net.lan","net.lan"]"#, "3"] {
            assert!(!value_ok("net", bad), "{bad}");
        }
        let file = edit(None, "mooki/x", &f, "net", r#"["net:*","net.lan"]"#).unwrap();
        assert_eq!(net_confirmed(Some(file.as_bytes()), "mooki/x", &f), vec!["net:*".to_owned(), "net.lan".to_owned()]);
        assert!(net_confirmed(Some(file.as_bytes()), "mooki/y", &f).is_empty());
        let (_, _, out) = record(Some(file.as_bytes()), &request("mooki/x", "net", r#"["net.lan"]"#), &of).unwrap();
        assert_eq!(net_confirmed(Some(out.as_bytes()), "mooki/x", &f), vec!["net.lan".to_owned()]);
        assert!(
            record(Some(file.as_bytes()), &request("mooki/x", "net", r#"["net:https://b.example.org"]"#), &of).is_err()
        );
        assert!(
            record(None, &request("mooki/z", "net", r#"["net:*"]"#), &of).is_err(),
            "never a confirmation of its own"
        );
    }

    /// B6: a yes is the copy's the player gave it to. Another copy of the id (a mod removed and another installed with
    /// its id, another source, its scripts edited) holds nothing of it, and an entry of no copy counts for nothing.
    #[test]
    fn an_entry_counts_only_for_the_copy_it_names() {
        let (a, b) = (from('a'), from('b'));
        let file = edit(None, "mooki/x", &a, "granted", r#"["memory.write"]"#).unwrap();
        let file = edit(Some(file.as_bytes()), "mooki/x", &a, "net", r#"["net:*"]"#).unwrap();
        let list = ModsList::parse(file.as_bytes()).unwrap();
        assert_eq!(entry(&list, "mooki/x", &a).and_then(|e| e.raw("granted")), Some(r#"["memory.write"]"#));
        assert!(entry(&list, "mooki/x", &b).is_none(), "another copy holds nothing");
        assert!(net_confirmed(Some(file.as_bytes()), "mooki/x", &b).is_empty());
        // (a yes for the other copy starts the entry again: the first copy's grants are gone)
        let again = edit(Some(file.as_bytes()), "mooki/x", &b, "granted", "[]").unwrap();
        let list = ModsList::parse(again.as_bytes()).unwrap();
        assert_eq!(list.mods.len(), 1);
        assert!(entry(&list, "mooki/x", &a).is_none());
        assert_eq!(list.mods[0].raw("net"), None, "the other copy's network confirmations dropped");
        // (an entry without a "from": nothing)
        let bare = br#"{"mods":[{"id":"mooki/x","granted":["memory.write"],"net":["net:*"]}]}"#;
        assert!(entry(&ModsList::parse(bare).unwrap(), "mooki/x", &a).is_none());
        assert!(net_confirmed(Some(bare), "mooki/x", &a).is_empty());
        // (the builder narrows only the copy it finds itself, never one the game names)
        let other = |_: &str| Some(b.clone());
        assert_eq!(
            record(Some(file.as_bytes()), &request("mooki/x", "granted", "[\"memory.write\"]"), &other)
                .unwrap_err()
                .code(),
            4
        );
        assert_eq!(
            record(Some(file.as_bytes()), &request("mooki/x", "granted", "[]"), &|_| None).unwrap_err().code(),
            6
        );
        // (a "from" that is not one)
        assert_eq!(edit(None, "mooki/x", "sha256:00", "granted", "[]"), Err(TrustError::From));
        assert!(from_ok(&a) && from_ok(&format!("source:sha256:{}", "0".repeat(64))) && !from_ok("content:sha256:AB"));
    }

    #[test]
    fn the_builder_keeps_a_narrowing_and_nothing_else() {
        let (f, of) = (from('1'), |_: &str| Some(from('1')));
        let hash = format!("sha256:{}", "b".repeat(64));
        let file = edit(None, "mooki/x", &f, "granted", "[\"memory.read\",\"memory.write\"]").unwrap();
        let file = edit(Some(file.as_bytes()), "mooki/x", &f, "accepted", &hash).unwrap();
        let t = Some(file.as_bytes());
        // (a grant taken back: kept)
        let (id, key, out) = record(t, &request("mooki/x", "granted", "[\"memory.read\"]"), &of).unwrap();
        assert_eq!((id.as_str(), key.as_str()), ("mooki/x", "granted"));
        let kept = ModsList::parse(out.as_bytes()).unwrap();
        assert_eq!(kept.entry("mooki/x").unwrap().raw("granted"), Some("[\"memory.read\"]"));
        assert!(record(t, &request("mooki/x", "granted", "[]"), &of).is_ok(), "every grant taken back");
        assert!(record(t, &request("mooki/x", "accepted", &hash), &of).is_ok(), "the hash it holds already");
        // (a widening: refused)
        let other = format!("sha256:{}", "c".repeat(64));
        assert_eq!(record(t, &request("mooki/x", "accepted", &other), &of).unwrap_err().code(), 4);
        assert_eq!(record(t, &request("mooki/x", "granted", "[\"hooks.unsafe\"]"), &of).unwrap_err().code(), 4);
        assert_eq!(record(None, &request("mooki/new", "granted", "[\"memory.read\"]"), &of).unwrap_err().code(), 4);
        assert_eq!(record(None, &request("mooki/new", "accepted", &hash), &of).unwrap_err().code(), 4);
        assert_eq!(
            record(Some(b"not json".as_slice()), &request("mooki/x", "granted", "[]"), &of).unwrap_err().code(),
            4
        );
        // (a request that is not one)
        assert_eq!(record(t, b"mooki/x\0granted\0[]", &of).unwrap_err(), RecordError::Frame);
        assert_eq!(record(t, b"mooki/x\0granted\0[]\0more\0", &of).unwrap_err(), RecordError::Frame);
        assert_eq!(record(t, &request("mooki/x", "enabled", "true"), &of).unwrap_err(), RecordError::Value);
        assert_eq!(record(t, &request("mooki/x", "granted", "[\"storage\"]"), &of).unwrap_err(), RecordError::Value);
        assert_eq!(record(t, &request("", "granted", "[]"), &of).unwrap_err(), RecordError::Id);
    }

    /// A change that would make the file [`LIST_MAX`] bytes or more is refused, the file kept as it was: every reader
    /// (the game's, the builder's) takes nothing from such a file, so it would lose every yes it holds.
    #[test]
    fn a_change_that_would_make_the_file_too_large_to_read_is_refused() {
        let (f, pad) = (from('1'), from('2'));
        // (the file compact, as an edit writes one near the limit: the size the limit is held to)
        let padded = |n: usize| {
            let one = edit(None, "mooki/x", &f, "accepted", &format!("sha256:{}", "a".repeat(64))).unwrap();
            edit(Some(one.as_bytes()), "pad/x", &pad, "net", &format!("[\"net:https://{}.example\"]", "a".repeat(n)))
                .map(|t| compact(&t))
        };
        let base = padded(0).unwrap().len();
        // (one byte under the limit: a change that adds nothing passes, one that adds any is refused)
        let full = padded(LIST_MAX - 1 - base).unwrap();
        assert_eq!(full.len(), LIST_MAX - 1);
        assert!(edit(Some(full.as_bytes()), "mooki/x", &f, "accepted", &format!("sha256:{}", "a".repeat(64))).is_ok());
        let more = edit(Some(full.as_bytes()), "mooki/x", &f, "granted", "[\"exefs\"]");
        assert!(matches!(more, Err(TrustError::TooLarge(n)) if n > LIST_MAX - 1), "{more:?}");
        assert_eq!(more.unwrap_err().code(), 5);
        assert!(matches!(padded(LIST_MAX - base), Err(TrustError::TooLarge(n)) if n == LIST_MAX));
        // (the builder's narrowing too: a file a change would take over the limit is left as it is)
        let of = |_: &str| Some(from('1'));
        assert_eq!(record(Some(full.as_bytes()), &request("mooki/x", "granted", "[]"), &of).unwrap_err().code(), 7);
    }

    /// A grant taken back from a compact file just under the limit is kept, though the file written the usual way would
    /// pass it: what narrows the file always fits (the builder's narrowing of a confined game's ask, the game's own).
    #[test]
    fn a_grant_taken_back_from_a_compact_file_at_the_limit_is_kept() {
        let (f, pad) = (from('1'), from('2'));
        // (a file as another program writes it: no whitespace between its tokens)
        let squeeze = |t: &str| compact(t);
        // (a string's escapes are its own: an escaped quote does not end it, its spaces stay)
        assert_eq!(compact("{ \"a \\\" b\" : [ \" x \\\\\" , 1 ] }"), "{\"a \\\" b\":[\" x \\\\\",1]}");
        let padded = |n: usize| {
            let one = edit(None, "mooki/x", &f, "granted", "[\"memory.read\",\"memory.write\"]").unwrap();
            let two = edit(
                Some(one.as_bytes()),
                "pad/x",
                &pad,
                "net",
                &format!("[\"net:https://{}.example\"]", "a".repeat(n)),
            )
            .unwrap();
            squeeze(&two)
        };
        let base = padded(0).len();
        let full = padded(LIST_MAX - 1 - base);
        assert_eq!(full.len(), LIST_MAX - 1);
        let of = |_: &str| Some(from('1'));
        let (_, _, out) = record(Some(full.as_bytes()), &request("mooki/x", "granted", "[\"memory.read\"]"), &of)
            .expect("a grant taken back is kept");
        assert!(out.len() < LIST_MAX, "{} bytes", out.len());
        let list = ModsList::parse(out.as_bytes()).unwrap();
        assert_eq!(entry(&list, "mooki/x", &f).unwrap().raw("granted"), Some("[\"memory.read\"]"));
        assert!(list.entry("pad/x").is_some(), "the rest of the file as it was");
    }

    #[test]
    fn its_place() {
        let p = std::path::Path::new("/p/ana");
        assert_eq!(path(p), p.join("trust.json"));
        #[cfg(feature = "runtime")]
        {
            assert_eq!(FILE, profile_mods::TRUST, "the profile's trust file is the game's rule's");
            assert_eq!(FROM, code_mods::FROM, "the key is code_mods'");
            assert!(from_ok(&code_mods::from_source("a/b", "https://x.example/m")));
        }
    }

    #[test]
    fn edits_keep_the_file_and_check_the_value() {
        let f = from('1');
        let hash = format!("sha256:{}", "a".repeat(64));
        let one = edit(None, "a/b", &f, "accepted", &hash).unwrap();
        let two = edit(Some(one.as_bytes()), "a/b", &f, "granted", "[\"memory.read\"]").unwrap();
        let l = ModsList::parse(two.as_bytes()).unwrap();
        assert_eq!(l.mods.len(), 1);
        assert_eq!(l.mods[0].raw("granted"), Some("[\"memory.read\"]"));
        assert_eq!(l.mods[0].string("accepted"), Some(Some(hash.clone())), "the same copy's yes kept");
        assert_eq!(edit(None, "a/b", &f, "granted", "[\"state.read\"]"), Err(TrustError::Value));
        assert_eq!(edit(None, "a/b", &f, "granted", "[\"memory.read\",\"memory.read\"]"), Err(TrustError::Value));
        assert_eq!(edit(None, "", &f, "accepted", &hash), Err(TrustError::Id));
    }

    #[test]
    fn granted_lists_join() {
        let g = granted(Some("[\"storage\",\"memory.read\"]"), Some("[\"memory.write\",\"storage\"]"));
        assert_eq!(g.as_deref(), Some("[\"storage\",\"memory.write\"]"));
        assert_eq!(granted(None, None), None);
        assert_eq!(granted(Some("[]"), None).as_deref(), Some("[]"));
    }
}
