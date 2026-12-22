//! A pack's settings are keyed by both mod id and setting id. They never enter the engine's flat line map.
//! Only the player's overrides are written. A reset removes the override, so a later release can change the preset.

use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Mutex, PoisonError};

use serde_json::Value as Json;
use toml::{Table, Value};

use super::service::{line_value, options_text};
use crate::manifest::setting::{SettingSpec, SettingType};

/// A table the profile keeps, even while playing a pack.
#[must_use]
pub fn shared(id: &str) -> bool {
    id == "lines" || id.starts_with("system/")
}

/// A preset or saved line checked by the mod's declaration, including the menu's choice labels.
#[must_use]
pub fn value(spec: &SettingSpec, v: &Value) -> Option<Json> {
    let text = match v {
        Value::String(s) => {
            if let SettingType::Choice { options } = &spec.kind
                && let Some(i) = options.iter().position(|o| super::choice_name(o) == super::choice_name(s))
            {
                return line_value(spec, &i.to_string());
            }
            return line_value(spec, s);
        }
        Value::Integer(n) => n.to_string(),
        Value::Boolean(b) => b.to_string(),
        Value::Float(n) => n.to_string(),
        _ => return None,
    };
    line_value(spec, &text)
}

/// A valid setting as the pack's TOML stores it. Use the same keybind text as the ordinary settings file.
#[must_use]
pub fn encoded(spec: &SettingSpec, v: &Json) -> Value {
    match v {
        Json::Bool(b) => Value::Boolean(*b),
        Json::Number(n) => {
            let text = options_text(spec, v);
            text.parse::<i64>().map_or_else(|_| Value::Float(n.as_f64().unwrap_or_default()), Value::Integer)
        }
        _ => Value::String(options_text(spec, v)),
    }
}

fn load(path: &Path) -> io::Result<Table> {
    let text = match std::fs::read_to_string(path) {
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(Table::new()),
        read => read?,
    };
    let mut tables = text.parse::<Table>().map_err(io::Error::other)?;
    tables.retain(|id, _| {
        if shared(id) {
            host_sys::log::warn(&format!("mods: {}: ignoring the profile's table {id}", path.display()));
            return false;
        }
        true
    });
    Ok(tables)
}

/// Both layers of a pack, shared by the game and the builder's offline settings service.
#[derive(Debug)]
pub struct PackSettings {
    path: PathBuf,
    overrides: Mutex<Table>,
    presets: Table,
    writable: bool,
    dirty: AtomicBool,
}

impl PackSettings {
    /// The player's settings and the installed release's read-only presets. Leave unreadable files intact.
    #[must_use]
    pub fn open(dir: &Path) -> Self {
        let read = |path: &Path| match load(path) {
            Ok(t) => Some(t),
            Err(e) => {
                host_sys::log::warn(&format!("mods: {} could not be read ({e}), left unchanged", path.display()));
                None
            }
        };
        let path = dir.join("settings/settings.toml");
        let overrides = read(&path);
        Self {
            path,
            writable: overrides.is_some(),
            overrides: Mutex::new(overrides.unwrap_or_default()),
            presets: read(&dir.join("release/settings.toml")).unwrap_or_default(),
            dirty: AtomicBool::new(false),
        }
    }

    fn get(tables: &Table, id: &str, s: &SettingSpec) -> Option<Json> {
        let table = tables.get(id)?.as_table()?;
        let v = table.get(&s.id).or_else(|| s.renamed_from.iter().find_map(|old| table.get(old)))?;
        value(s, v)
    }

    pub(super) fn saved(&self, id: &str, s: &SettingSpec) -> Option<Json> {
        Self::get(&self.overrides.lock().unwrap_or_else(PoisonError::into_inner), id, s)
    }

    /// Whether the player's settings keep anything for `s`, one of its values or not.
    pub(super) fn keeps(&self, id: &str, s: &SettingSpec) -> bool {
        let tables = self.overrides.lock().unwrap_or_else(PoisonError::into_inner);
        let table = tables.get(id).and_then(Value::as_table);
        table.is_some_and(|t| std::iter::once(&s.id).chain(&s.renamed_from).any(|k| t.contains_key(k)))
    }

    /// Whether the player's settings are written: not when their file could not be read.
    pub(super) fn writable(&self) -> bool {
        self.writable
    }

    pub(super) fn preset(&self, id: &str, s: &SettingSpec) -> Option<Json> {
        if s.secret() { None } else { Self::get(&self.presets, id, s) }
    }

    pub(super) fn put(&self, id: &str, s: &SettingSpec, v: Option<&Json>) -> bool {
        if !self.writable || shared(id) {
            return false;
        }
        let mut tables = self.overrides.lock().unwrap_or_else(PoisonError::into_inner);
        let Some(table) = tables.entry(id).or_insert_with(|| Value::Table(Table::new())).as_table_mut() else {
            return false;
        };
        for old in &s.renamed_from {
            table.remove(old);
        }
        match v {
            Some(v) => {
                table.insert(s.id.clone(), encoded(s, v));
            }
            None => {
                table.remove(&s.id);
            }
        }
        if table.is_empty() {
            tables.remove(id);
        }
        self.dirty.store(true, Ordering::Release);
        true
    }

    /// Flush only a changed file through the caller's writer. A failed write can be retried.
    pub fn flush(&self, write: impl FnOnce(&Path, &str) -> io::Result<()>) -> io::Result<bool> {
        if !self.dirty.swap(false, Ordering::AcqRel) {
            return Ok(false);
        }
        let text = toml::to_string(&*self.overrides.lock().unwrap_or_else(PoisonError::into_inner));
        text.map_err(io::Error::other)
            .and_then(|t| write(&self.path, &t))
            .inspect_err(|_| {
                self.dirty.store(true, Ordering::Release);
            })
            .map(|()| true)
    }
}
