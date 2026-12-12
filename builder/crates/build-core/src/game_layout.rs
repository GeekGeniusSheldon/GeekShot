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

/// In a game folder built from an unpacked dump whose files could not be hard-linked into it: the dump's romfs
/// folder, which the game reads where it is (its path, UTF-8, nothing else). Beside the image, as the RomFS index of a
/// .nup's build is. The game reads it before a `romfs` folder or an index (host/hos_main.c): it goes in and out with a
/// build's swap, so a build stopped half way, or an old folder that could not be removed, changes nothing the game
/// reads.
pub const ROMFS_NOTE: &str = "longshot_romfs.dir";

/// The longest path [`ROMFS_NOTE`] may hold, in bytes: the game joins each file's name to it in buffers of
/// `HOS_ROMFS_PATH` (host/romfs.h, 1024), and this leaves the longest name its room.
pub const ROMFS_NOTE_MOST: usize = 600;

/// The romfs folder the note at `note` ([`ROMFS_NOTE`]) names: `None` when there is no note, or what it holds is no
/// whole path.
pub fn romfs_noted(note: &Path) -> Option<PathBuf> {
    let text = std::fs::read_to_string(note).ok()?;
    (romfs_path_fits(&text) && Path::new(&text).is_absolute()).then(|| PathBuf::from(&text))
}

/// Whether [`ROMFS_NOTE`] may hold `text`: short enough, and no control character (a sandbox's plan is lines).
pub fn romfs_path_fits(text: &str) -> bool {
    text.len() <= ROMFS_NOTE_MOST && !text.chars().any(char::is_control)
}

/// The folder the game's sandbox may read for the note at `note`: the one it names, only when it is the romfs of the
/// dump the record of game folder `game` says it was built from. A note changed to name another folder (the player's
/// home) gets no read of it.
pub fn romfs_granted(game: &Path, note: &Path) -> Option<PathBuf> {
    let noted = romfs_noted(note)?;
    let record = std::fs::read(game.join("longshot_build.json")).ok()?;
    let record = serde_json::from_slice::<serde_json::Value>(&record).ok()?;
    let built_from = record.pointer("/game/folder/romfs")?.as_str()?;
    (std::fs::canonicalize(&noted).ok()? == std::fs::canonicalize(built_from).ok()?).then_some(noted)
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

    /// The sandbox reads the folder a note names only when the build record names the same dump.
    #[test]
    fn a_noted_romfs_is_granted_only_as_the_record_s_dump() {
        let d = std::env::temp_dir().join(format!("ls-romfs-granted-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        let (game, romfs, other) = (d.join("game"), d.join("dump/romfs"), d.join("home"));
        for f in [&game, &romfs, &other] {
            std::fs::create_dir_all(f).unwrap();
        }
        let note = game.join(ROMFS_NOTE);
        std::fs::write(&note, romfs.to_str().unwrap()).unwrap();
        assert_eq!(romfs_granted(&game, &note), None, "no record");
        let record = serde_json::json!({"game": {"folder": {"romfs": romfs, "exefs": d.join("dump/exefs")}}});
        std::fs::write(game.join("longshot_build.json"), record.to_string()).unwrap();
        assert_eq!(romfs_granted(&game, &note), Some(romfs.clone()));
        std::fs::write(&note, other.to_str().unwrap()).unwrap();
        assert_eq!(romfs_granted(&game, &note), None, "a note naming another folder");
        let _ = std::fs::remove_dir_all(&d);
    }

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
