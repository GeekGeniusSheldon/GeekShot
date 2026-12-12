//! A release's safety tier, as `search` and `details` give it: its risk (the riskiest of its permissions, by the
//! schema's tiers: `low`, `medium`, `high`, `unsafe`), whether it is of the unsafe tier, and whether it replaces game
//! files (a whole file in its `romfs/` or `romfslite/`, as the release says: [`replaces_game_file`]).

use api::bindings::Risk;
use api::manifest::permission;

use crate::repo::Release;

/// Whether a mod's file (its path in the mod, with `/`) is a whole game file, what `replaces_game_files` says: a file
/// of `romfs/` or `romfslite/` but an asset patch (`.lspatch`, the author's changes alone). A release of patches
/// alone (asset patches, `romfs_ext/`'s IPS patches and stubs, typed patches) does not replace game files.
#[must_use]
pub fn replaces_game_file(path: &str) -> bool {
    (path.starts_with("romfs/") || path.starts_with("romfslite/"))
        && !path.to_ascii_lowercase().ends_with(content::binpatch::EXTENSION)
}

/// The rank of a risk, low first.
fn rank(r: Risk) -> u8 {
    match r {
        Risk::Low => 0,
        Risk::Medium => 1,
        Risk::High => 2,
        Risk::Unsafe => 3,
    }
}

/// A risk's name.
#[must_use]
pub fn name(r: Risk) -> &'static str {
    match r {
        Risk::Low => "low",
        Risk::Medium => "medium",
        Risk::High => "high",
        Risk::Unsafe => "unsafe",
    }
}

/// The riskiest of the permissions (`low` for none). A permission the schema does not have is `unsafe`: nothing
/// unknown is called safe.
#[must_use]
pub fn risk_of(permissions: &[String]) -> Risk {
    permissions
        .iter()
        .map(|p| permission::info(p).map_or(Risk::Unsafe, |i| i.risk))
        .max_by_key(|r| rank(*r))
        .unwrap_or(Risk::Low)
}

/// A release's tier as JSON's keys: `risk`, `unsafe`, `replaces_game_files`.
#[must_use]
pub fn of(r: &Release) -> (&'static str, bool, bool) {
    let risk = risk_of(&r.permissions);
    (name(risk), risk == Risk::Unsafe, r.replaces_game_files)
}

/// Whether a release is of the unsafe tier.
#[must_use]
pub fn is_unsafe(r: &Release) -> bool {
    risk_of(&r.permissions) == Risk::Unsafe
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_riskiest_permission_decides() {
        let s = |v: &[&str]| v.iter().map(|p| (*p).to_owned()).collect::<Vec<_>>();
        assert_eq!(name(risk_of(&[])), "low");
        assert_eq!(risk_of(&s(&["exefs"])), Risk::Unsafe);
        assert_eq!(risk_of(&s(&["no-such-permission"])), Risk::Unsafe, "unknown is never safe");
        let r = Release { permissions: s(&["exefs"]), replaces_game_files: true, ..Release::default() };
        assert_eq!(of(&r), ("unsafe", true, true));
    }

    #[test]
    fn asset_patches_are_not_whole_game_files() {
        assert!(replaces_game_file("romfs/UI/a.zs") && replaces_game_file("romfslite/a.bin"));
        assert!(!replaces_game_file("romfs/UI/a.zs.lspatch") && !replaces_game_file("romfs/UI/a.zs.LSPATCH"));
        assert!(!replaces_game_file("romfs_ext/a.bin.ips") && !replaces_game_file("patches/a.json"));
    }
}
