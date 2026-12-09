//! Installed game files. Flat folders remain readable by developer tools and older releases.
use std::path::{Path, PathBuf};

/// A new build carries its game image in data/. Development and earlier builds keep it at the root.
pub fn organized(game: &Path) -> bool {
    game.join("data/image.bin").is_file()
}

/// Resolve a packaged asset for a game or a flat preparation workspace.
pub fn data(game: &Path) -> PathBuf {
    if organized(game) { game.join("data") } else { game.to_owned() }
}

/// Logs and reports belonging to this run.
pub fn diagnostics(game: &Path) -> PathBuf {
    if organized(game) { game.join("diagnostics") } else { game.to_owned() }
}

/// Per-build defaults. Player preferences live in the profile.
pub fn config(game: &Path) -> PathBuf {
    if organized(game) { game.join("config") } else { game.to_owned() }
}

/// The game process's file name: never started by a player (the builder, `Longshot.exe` or `Longshot`, is the
/// game and starts it; started any other way it refuses, host/builder_channel.c). A name nobody would take for the
/// game's own program. NVIDIA's Linux driver files its shader cache by it: renaming it starts that cache afresh once.
pub fn program_name(windows: bool) -> &'static str {
    if windows { "longshot-game.exe" } else { "longshot-game" }
}

/// [`program_name`] for this system.
pub fn program_name_here() -> &'static str {
    program_name(cfg!(windows))
}

/// The game keeps its mods' grant queue with each tree of saves (`game/features.txt`; the api's
/// `items::journal_path`): a launcher profile's start of it is neither granted nor made the user folder's
/// `longshot_mod_items.txt`, which an older game reads in every run (the sandboxes' gathers).
pub const ITEMS_PER_SAVE_TREE: &str = "items_per_save_tree";

/// The game folder `game`'s game does `feature` (a name of `game/features.txt`): its build record's `features`
/// (`longshot_build.json`), else its `longshot_version.txt`'s `features=` line (a folder built before the record kept
/// them). False when neither names it: a game the builder cannot tell about is given what an older one needs.
pub fn has_feature(game: &Path, feature: &str) -> bool {
    let record = std::fs::read(game.join("longshot_build.json"))
        .ok()
        .and_then(|b| serde_json::from_slice::<serde_json::Value>(&b).ok());
    let listed = record.as_ref().and_then(|r| r.get("features")?.as_array().filter(|f| !f.is_empty()).cloned());
    if let Some(list) = listed {
        return list.iter().any(|f| f.as_str() == Some(feature));
    }
    std::fs::read_to_string(game.join("longshot_version.txt"))
        .unwrap_or_default()
        .lines()
        .find_map(|l| l.strip_prefix("features="))
        .is_some_and(|f| f.split(',').any(|n| n.trim() == feature))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A feature is read from the build record, else the version file; a folder with neither has none.
    #[test]
    fn a_game_s_feature_is_its_record_s_else_its_version_file_s() {
        let d = std::env::temp_dir().join(format!("ls-game-features-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        assert!(!has_feature(&d, ITEMS_PER_SAVE_TREE), "an empty folder: none");
        std::fs::write(d.join("longshot_version.txt"), "version=v1\nfeatures=profile, items_per_save_tree\n").unwrap();
        assert!(has_feature(&d, ITEMS_PER_SAVE_TREE), "the version file's line");
        std::fs::write(d.join("longshot_build.json"), r#"{"format":1,"features":["profile"]}"#).unwrap();
        assert!(!has_feature(&d, ITEMS_PER_SAVE_TREE), "the record's list, over the version file's");
        std::fs::write(d.join("longshot_build.json"), r#"{"format":1,"features":["profile","items_per_save_tree"]}"#)
            .unwrap();
        assert!(has_feature(&d, ITEMS_PER_SAVE_TREE));
        assert!(!has_feature(&d, "items_per"), "a whole name only");
        let _ = std::fs::remove_dir_all(&d);
    }
}
