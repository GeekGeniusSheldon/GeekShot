//! A mod folder's manifest file: `mod.toml` ([`NAME`]).
//!
//! A `mod.toml` is read into the JSON value of the same manifest ([`to_json`], [`to_value`]), and everything after
//! that (the game's `api::manifest::parse`, the tools' reading of the fields as written) sees JSON only, so the rules,
//! the limits and the JSON Schema (`website/public/schemas/mod.schema.json`) are written once, for that value.
//!
//! What TOML has and JSON has not: a date or time is read as its text (no field of the manifest is one, so the
//! manifest's reader refuses it where a string is not wanted); `nan` and `inf` are refused here.
//!
//! For an editor, a `mod.toml`'s first line names the schema, as taplo (Even Better TOML) reads it: [`SCHEMA_LINE`].
//!
//! Every reader of a mod's folder finds its manifest here: the game's loader, the builder, the modtool and schema-gen.
//! Nothing else is a manifest: the signed repository index, a profile and the builder's documents stay JSON.

use std::fmt;
use std::io::Read as _;
use std::path::{Path, PathBuf};

/// The manifest's file name.
pub const NAME: &str = "mod.toml";
/// The manifest's file name in the older format, which is no longer read.
pub const OLD_NAME: &str = "mod.json";
/// What a mod that has [`OLD_NAME`] and no [`NAME`] is told.
pub const OLD_FORMAT: &str =
    "This mod uses an older mod format (mod.json): its author needs to republish it for this version.";
/// The manifest's JSON Schema, as published (`api::manifest::schema::URL` is the same).
pub const SCHEMA_URL: &str = "https://longshot.magicbean.dev/schemas/mod.schema.json";
/// The first line of a `mod.toml` that names the schema for taplo and Even Better TOML.
pub const SCHEMA_LINE: &str = "#:schema https://longshot.magicbean.dev/schemas/mod.schema.json";

/// Whether `name` is the manifest's file name.
#[must_use]
pub fn is_name(name: &str) -> bool {
    name == NAME
}

/// Whether `name` is the older format's manifest file name (a `mod.json`, in any case of letters).
#[must_use]
pub fn is_old_name(name: &str) -> bool {
    name.eq_ignore_ascii_case(OLD_NAME)
}

/// Whether the folder `dir` has a manifest file.
#[must_use]
pub fn has(dir: &Path) -> bool {
    dir.join(NAME).is_file()
}

/// Why a manifest's text is not a manifest's value: its line when known, and the parser's message.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SyntaxError {
    /// The line (from 1) where the parser stopped, when it said.
    pub line: Option<usize>,
    /// The parser's message.
    pub message: String,
}

impl fmt::Display for SyntaxError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self.line {
            Some(line) => write!(f, "{NAME}:{line}: {}", self.message),
            None => write!(f, "{NAME}: {}", self.message),
        }
    }
}

impl std::error::Error for SyntaxError {}

/// The manifest's JSON text: a `mod.toml`'s read and written again as the JSON of the same value.
pub fn to_json(text: &[u8]) -> Result<Vec<u8>, SyntaxError> {
    let mut out = String::new();
    write_json(&toml::Value::Table(toml_table(text)?), &mut out)
        .map_err(|message| SyntaxError { line: None, message })?;
    Ok(out.into_bytes())
}

/// The manifest's value, as JSON, with each setting's `options` given as tables flattened to the lists the game's
/// checks read ([`options_of_tables`]): what the repository's checks and tools read a manifest as.
pub fn to_value(text: &[u8]) -> Result<serde_json::Value, SyntaxError> {
    let mut v =
        json_of(toml::Value::Table(toml_table(text)?)).map_err(|message| SyntaxError { line: None, message })?;
    if let Some(list) = v.get_mut("settings").and_then(serde_json::Value::as_array_mut) {
        for s in list {
            let flat = s
                .as_object()
                .map(options_of_tables)
                .transpose()
                .map_err(|message| SyntaxError { line: None, message })?;
            if let Some(flat) = flat.flatten() {
                *s = serde_json::Value::Object(flat);
            }
        }
    }
    Ok(v)
}

/// The fields an option given as a table replaces: a table carries its own hint, capability, value and place, so the
/// lists beside `options` that said them an index at a time are refused with it.
const OPTION_LISTS: [&str; 5] = ["hints", "choiceNeeds", "notPickable", "shownOrder", "first"];

/// A choice's `options` given as a list of tables (`{ label, hint, value, needs, hidden }`, a bare label alone being
/// the shorthand of `{ label }`), as the fields the checks read: its labels in value order, and the `hints`,
/// `choiceNeeds`, `notPickable`, `shownOrder` and `first` that go with them. `None` for a list of bare labels, which
/// is read as it is.
///
/// The list's order is the order the menu shows. `value` is what the options file and the snapshot hold for the
/// option (every option gives one or none): the values are whole numbers that make one run, `first` the lowest, and
/// the list is kept in value order, its own order given as `shownOrder`. `default` then names an option by its
/// `value`, not its place. `needs` is the capability the option needs of this PC (`choiceNeeds`), `hidden` an option
/// shown but never picked (`notPickable`).
pub fn options_of_tables(
    obj: &serde_json::Map<String, serde_json::Value>,
) -> Result<Option<serde_json::Map<String, serde_json::Value>>, String> {
    let Some(list) = obj.get("options").and_then(serde_json::Value::as_array) else { return Ok(None) };
    if !list.iter().any(serde_json::Value::is_object) {
        return Ok(None);
    }
    if let Some(field) = OPTION_LISTS.iter().find(|f| obj.contains_key(**f)) {
        return Err(format!("\"{field}\" goes in each option when the options are tables"));
    }
    let table = |o: &serde_json::Value| -> Result<serde_json::Map<String, serde_json::Value>, String> {
        match o {
            serde_json::Value::String(label) => {
                Ok(serde_json::Map::from_iter([("label".to_owned(), serde_json::Value::String(label.clone()))]))
            }
            serde_json::Value::Object(t) => {
                if let Some(key) =
                    t.keys().find(|k| !["label", "hint", "value", "needs", "hidden"].contains(&k.as_str()))
                {
                    return Err(format!("an option has no \"{key}\": label, hint, value, needs, hidden"));
                }
                // (each field is its own type: a mistyped one is found here, never left to do nothing)
                let typed = [
                    ("label", t.get("label").is_none_or(serde_json::Value::is_string)),
                    ("hint", t.get("hint").is_none_or(serde_json::Value::is_string)),
                    ("needs", t.get("needs").is_none_or(serde_json::Value::is_string)),
                    ("hidden", t.get("hidden").is_none_or(serde_json::Value::is_boolean)),
                    ("value", t.get("value").is_none_or(|v| v.as_i64().is_some())),
                ];
                if let Some((field, _)) = typed.iter().find(|(_, ok)| !ok) {
                    return Err(format!(
                        "an option's \"{field}\" is {}",
                        match *field {
                            "hidden" => "true or false",
                            "value" => "a whole number",
                            _ => "text",
                        }
                    ));
                }
                Ok(t.clone())
            }
            _ => Err("an option is a label or a table with a \"label\"".into()),
        }
    };
    let tables: Vec<_> = list.iter().map(table).collect::<Result<_, _>>()?;
    let n = tables.len();
    let given = tables.iter().filter(|t| t.contains_key("value")).count();
    if given != 0 && given != n {
        return Err("every option gives a \"value\", or none does".into());
    }
    let values: Vec<i64> = if given == 0 {
        (0..n as i64).collect()
    } else {
        tables
            .iter()
            .map(|t| t["value"].as_i64().ok_or("an option's \"value\" is a whole number"))
            .collect::<Result<_, _>>()?
    };
    // (the list kept in value order, as the checks and the saved settings count it)
    let mut order: Vec<usize> = (0..n).collect();
    order.sort_by_key(|i| values[*i]);
    let first = values[order[0]];
    if order.windows(2).any(|w| values[w[0]].checked_add(1) != Some(values[w[1]])) {
        return Err("the options' values are whole numbers one after another, each once".into());
    }
    let mut out = obj.clone();
    let kept: Vec<&serde_json::Map<String, serde_json::Value>> = order.iter().map(|i| &tables[*i]).collect();
    let field = |key: &str| kept.iter().map(|t| t.get(key).cloned()).collect::<Vec<_>>();
    let labels: Vec<serde_json::Value> =
        field("label").into_iter().map(|l| l.unwrap_or(serde_json::Value::Null)).collect();
    out.insert("options".into(), serde_json::Value::Array(labels));
    let hints = field("hint");
    if hints.iter().any(Option::is_some) {
        out.insert(
            "hints".into(),
            serde_json::Value::Array(hints.into_iter().map(|h| h.unwrap_or_else(|| "".into())).collect()),
        );
    }
    let needs = field("needs");
    if needs.iter().any(Option::is_some) {
        out.insert(
            "choiceNeeds".into(),
            serde_json::Value::Array(needs.into_iter().map(|h| h.unwrap_or_else(|| "".into())).collect()),
        );
    }
    let hidden: Vec<serde_json::Value> = (0..n)
        .filter(|i| kept[*i].get("hidden").and_then(serde_json::Value::as_bool) == Some(true))
        .map(serde_json::Value::from)
        .collect();
    if !hidden.is_empty() {
        out.insert("notPickable".into(), serde_json::Value::Array(hidden));
    }
    if order.iter().enumerate().any(|(i, o)| i != *o) {
        // (each option's place in value order, in the order the list gave them)
        let mut place = vec![0usize; n];
        for (at, i) in order.iter().enumerate() {
            place[*i] = at;
        }
        out.insert(
            "shownOrder".into(),
            serde_json::Value::Array(place.into_iter().map(serde_json::Value::from).collect()),
        );
    }
    if first != 0 {
        out.insert("first".into(), serde_json::Value::from(first));
    }
    if given != 0
        && let Some(d) = obj.get("default")
    {
        let at = d
            .as_i64()
            .and_then(|d| values.iter().position(|v| *v == d))
            .and_then(|p| order.iter().position(|o| *o == p));
        out.insert("default".into(), serde_json::Value::from(at.ok_or("\"default\" is one of the options' values")?));
    }
    Ok(Some(out))
}

/// TOML's value as JSON's text, each table's keys in the order written (what a reader that keeps the JSON's order,
/// the schema crate's, sees of a `mod.toml`).
fn write_json(v: &toml::Value, out: &mut String) -> Result<(), String> {
    let text = |s: &str| serde_json::Value::String(s.to_owned()).to_string();
    match v {
        toml::Value::String(s) => out.push_str(&text(s)),
        toml::Value::Integer(i) => out.push_str(&i.to_string()),
        toml::Value::Float(f) => {
            let n = serde_json::Number::from_f64(*f).ok_or_else(|| format!("{f} is not a number JSON has"))?;
            out.push_str(&n.to_string());
        }
        toml::Value::Boolean(b) => out.push_str(if *b { "true" } else { "false" }),
        toml::Value::Datetime(d) => out.push_str(&text(&d.to_string())),
        toml::Value::Array(a) => {
            out.push('[');
            for (i, x) in a.iter().enumerate() {
                if i > 0 {
                    out.push(',');
                }
                write_json(x, out)?;
            }
            out.push(']');
        }
        toml::Value::Table(t) => {
            out.push('{');
            for (i, (k, x)) in t.iter().enumerate() {
                if i > 0 {
                    out.push(',');
                }
                out.push_str(&text(k));
                out.push(':');
                write_json(x, out)?;
            }
            out.push('}');
        }
    }
    Ok(())
}

fn toml_table(text: &[u8]) -> Result<toml::Table, SyntaxError> {
    let bad = |line, message: String| SyntaxError { line, message };
    let body = text.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(text);
    let body = std::str::from_utf8(body).map_err(|e| {
        let line = body.get(..e.valid_up_to()).map_or(1, |b| b.iter().filter(|&&c| c == b'\n').count() + 1);
        bad(Some(line), "not UTF-8 text".to_owned())
    })?;
    let table: toml::Table = toml::from_str(body).map_err(|e| {
        let line = e.span().map(|s| body.get(..s.start).map_or(1, |b| b.matches('\n').count() + 1));
        bad(line, e.message().trim_end().to_owned())
    })?;
    Ok(table)
}

/// TOML's value as JSON's.
fn json_of(v: toml::Value) -> Result<serde_json::Value, String> {
    use serde_json::Value as J;
    Ok(match v {
        toml::Value::String(s) => J::String(s),
        toml::Value::Integer(i) => J::from(i),
        toml::Value::Float(f) => {
            J::Number(serde_json::Number::from_f64(f).ok_or_else(|| format!("{f} is not a number JSON has"))?)
        }
        toml::Value::Boolean(b) => J::Bool(b),
        toml::Value::Datetime(d) => J::String(d.to_string()),
        toml::Value::Array(a) => J::Array(a.into_iter().map(json_of).collect::<Result<_, _>>()?),
        toml::Value::Table(t) => {
            J::Object(t.into_iter().map(|(k, v)| Ok((k, json_of(v)?))).collect::<Result<_, String>>()?)
        }
    })
}

/// A folder's manifest file, read.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct File {
    /// Its path.
    pub path: PathBuf,
    /// Its bytes as written.
    pub text: Vec<u8>,
}

impl File {
    /// Its JSON text ([`to_json`]), an error naming its path.
    pub fn json(&self) -> Result<Vec<u8>, ReadError> {
        to_json(&self.text).map_err(|e| ReadError::Syntax { path: self.path.clone(), error: e })
    }

    /// Its value ([`to_value`]), an error naming its path.
    pub fn value(&self) -> Result<serde_json::Value, ReadError> {
        to_value(&self.text).map_err(|e| ReadError::Syntax { path: self.path.clone(), error: e })
    }
}

/// Why a folder's manifest cannot be read.
#[derive(Debug, thiserror::Error)]
pub enum ReadError {
    /// It cannot be read.
    #[error("{}: {source}", path.display())]
    Io {
        /// The file.
        path: PathBuf,
        /// Why.
        #[source]
        source: std::io::Error,
    },
    /// It is larger than the reader takes.
    #[error("{}: larger than {max} bytes", path.display())]
    TooLarge {
        /// The file.
        path: PathBuf,
        /// The most taken.
        max: usize,
    },
    /// It is not TOML.
    #[error("{}{}: {}", path.display(), error.line.map(|l| format!(":{l}")).unwrap_or_default(), error.message)]
    Syntax {
        /// The file.
        path: PathBuf,
        /// What the parser said.
        error: SyntaxError,
    },
}

/// The manifest file of the folder `dir`, at most `max` bytes: `None` when it has none.
pub fn read(dir: &Path, max: usize) -> Result<Option<File>, ReadError> {
    if !has(dir) {
        return Ok(None);
    }
    let path = dir.join(NAME);
    let file = std::fs::File::open(&path).map_err(|source| ReadError::Io { path: path.clone(), source })?;
    let mut text = Vec::new();
    let limit = u64::try_from(max).unwrap_or(u64::MAX).saturating_add(1);
    file.take(limit).read_to_end(&mut text).map_err(|source| ReadError::Io { path: path.clone(), source })?;
    if text.len() > max {
        return Err(ReadError::TooLarge { path, max });
    }
    Ok(Some(File { path, text }))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scratch(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("mod-manifest-{name}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    const TOML_TEXT: &str = r#"#:schema https://longshot.magicbean.dev/schemas/mod.schema.json
id = "me/twin"
name = "Twin"
version = "1.0.0"
api = "0.3"
runtime = "js"
entry = "src/main.ts"
permissions = ["state.read"]

[game]
builds = ["*"]

[[settings]]
id = "speed"
type = "float"
default = 1.5
min = 0
"#;

    #[test]
    fn a_manifest_is_read_as_its_json_value() {
        let json = serde_json::json!({
            "id": "me/twin", "name": "Twin", "version": "1.0.0", "api": "0.3", "runtime": "js", "entry": "src/main.ts",
            "permissions": ["state.read"], "game": { "builds": ["*"] },
            "settings": [{ "id": "speed", "type": "float", "default": 1.5, "min": 0 }]
        });
        assert_eq!(to_value(TOML_TEXT.as_bytes()).unwrap(), json);
        let again: serde_json::Value = serde_json::from_slice(&to_json(TOML_TEXT.as_bytes()).unwrap()).unwrap();
        assert_eq!(again, json);
        // (the JSON text keeps the order written: a table's keys, not sorted)
        let text = to_json(b"z = 1\na = { y = 2, b = 3 }\n").unwrap();
        assert_eq!(std::str::from_utf8(&text).unwrap(), r#"{"z":1,"a":{"y":2,"b":3}}"#);
    }

    #[test]
    fn a_folder_has_its_mod_toml_or_none() {
        let d = scratch("find");
        assert!(read(&d, 1 << 20).unwrap().is_none() && !has(&d));
        std::fs::write(d.join("mod.json"), "{}").unwrap();
        assert!(read(&d, 1 << 20).unwrap().is_none() && !has(&d), "a mod.json is no manifest");
        std::fs::write(d.join(NAME), "id = \"a/b\"\n").unwrap();
        assert_eq!(read(&d, 1 << 20).unwrap().unwrap().path, d.join(NAME));
        assert!(has(&d) && is_name("mod.toml") && !is_name("mod.json"));
        assert!(is_old_name("mod.json") && !is_old_name("mod.toml"));
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn a_syntax_error_names_mod_toml_and_its_line() {
        let e = to_value(b"id = \"a/b\"\nname = \"x\"\nversion = = 1\n").unwrap_err();
        assert_eq!(e.line, Some(3), "{e}");
        assert!(e.to_string().starts_with("mod.toml:3: "), "{e}");
        let d = scratch("syntax");
        std::fs::write(d.join(NAME), "a = 1\n[b\n").unwrap();
        let e = read(&d, 1 << 20).unwrap().unwrap().value().unwrap_err().to_string();
        assert!(e.starts_with(&format!("{}:2: ", d.join(NAME).display())), "{e}");
        let _ = std::fs::remove_dir_all(&d);
    }

    #[test]
    fn what_json_cannot_hold_is_refused_or_kept_as_text() {
        assert!(to_value(b"x = nan\n").is_err());
        assert_eq!(to_value(b"x = 1979-05-27\n").unwrap()["x"], "1979-05-27");
        assert_eq!(to_value(b"\xEF\xBB\xBFx = 1\n").unwrap()["x"], 1);
    }

    #[test]
    fn a_too_large_manifest_is_refused() {
        let d = scratch("large");
        std::fs::write(d.join(NAME), "a = 1").unwrap();
        assert!(matches!(read(&d, 4), Err(ReadError::TooLarge { .. })));
        assert!(read(&d, 5).is_ok());
        let _ = std::fs::remove_dir_all(&d);
    }
}
