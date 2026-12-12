//! Private settings when making a pack, and the portable subset when exporting a release.
use super::*;
use api::disk::DiskError;
use api::settings::Store;
use api::storage::{Scope, file_max};

/// Copy only listed mods' settings. Never copy their ordinary data, another list's settings or a save.
/// The original list's path identifies its store. The pack's private store uses a stable list name.
pub(crate) fn copy_profile_settings(profile: &Path, stage: &Path, ids: impl Iterator<Item = String>) -> Result<()> {
    let user = default_user(Some(profile), profile);
    copy_from(&user, profile, stage, ids)
}

pub(super) fn copy_from(user: &Path, profile: &Path, stage: &Path, ids: impl Iterator<Item = String>) -> Result<()> {
    let cfg = storage_config(user, Some(profile), Arc::new(OsDisk));
    let list = format!("profile/{}", cfg.profile().0);
    for id in ids {
        let name = api::storage::file_name(&format!("{id}+settings"));
        for (scope, from, to) in
            [(Scope::Global, "global", "global"), (Scope::Profile, list.as_str(), "profile/default")]
        {
            let path = format!("modstore/{from}/{name}");
            let bytes = match OsDisk.read_inside(user, &path, file_max(scope)) {
                Ok(bytes) => bytes,
                Err(DiskError::Missing) => continue,
                Err(e) => return Err(Error::Failed(format!("{path}: {e}"))),
            };
            let dest = stage.join("modstore").join(to).join(&name);
            build_core::fsx::write_atomic(&dest, &bytes).map_err(|e| Error::Failed(e.to_string()))?;
        }
    }
    Ok(())
}

/// Export only current, declared, non-secret values. Fold the global and profile settings into the same
/// tables as options. Never open a save or include data files in the archive.
pub(crate) fn pack_presets(dir: &Path, manifests: &[ModManifest], mut tables: toml::Table) -> Result<toml::Table> {
    if let Some(id) = tables.keys().find(|id| api::settings::pack::shared(id)) {
        return Err(Error::Failed(format!("reserved preset table {id}")));
    }
    let disk = Arc::new(ReadOnly(Arc::new(OsDisk)));
    let storage = Storage::new(storage_config(dir, Some(dir), disk));
    let mut presets = toml::Table::new();
    for m in manifests {
        let lines = tables.remove(&m.id);
        let mut table = toml::Table::new();
        for s in m.settings.iter().filter(|s| !s.secret()) {
            let saved = if matches!(s.store, Store::Global | Store::Profile) {
                storage
                    .setting_get(&m.id, m.version, s.scope, &s.id)
                    .map_err(|_| Error::Failed(format!("{}: settings written by a newer version", m.id)))?
                    .and_then(|v| serde_json::from_str::<Value>(&v).ok())
                    .filter(|v| api::manifest::setting::value_ok(s, v).is_ok())
            } else {
                None
            };
            let value = saved.or_else(|| {
                let t = lines.as_ref()?.as_table()?;
                let v = t.get(&s.id).or_else(|| s.renamed_from.iter().find_map(|k| t.get(k)))?;
                api::settings::pack::value(s, v)
            });
            if let Some(v) = value
                && api::manifest::setting::json_of(s, &v) != api::manifest::setting::json_of(s, &s.default)
            {
                table.insert(s.id.clone(), api::settings::pack::encoded(s, &v));
            }
        }
        if !table.is_empty() {
            presets.insert(m.id.clone(), toml::Value::Table(table));
        }
    }
    Ok(presets)
}
