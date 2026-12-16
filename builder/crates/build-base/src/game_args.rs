//! The game's command line as the game reads it (host/hos_main.c `game_main`, its switches host/prepare_args.h's): the
//! one reader of it for the user folder (build-core's user_folder), both sandboxes and the game's own mod switches
//! (game/crates/longshot-game/src/mod_tests.rs), so none of them takes a switch's value for a switch, or either for the
//! image, where another does not.

use std::ffi::OsStr;

/// What the game's command line says, as `S` (`OsString` on Linux, `String` on Windows); of a switch given twice, the
/// last.
#[derive(Debug, PartialEq, Eq)]
pub struct GameArgs<S> {
    /// The game's image: the first argument that is neither a switch nor a switch's value.
    pub image: Option<S>,
    /// `--romfs <dir>`.
    pub romfs: Option<S>,
    /// `--user <dir>`.
    pub user: Option<S>,
    /// `--mod-tests <folder>`: the test mode's folder (game/crates/longshot-game/src/mod_tests.rs `game_start_args`).
    pub mod_tests: Option<S>,
    /// `--mod-dev`: the mods' dev mode.
    pub mod_dev: bool,
    /// `--prepare-shaders` as the first argument: the build's shader preparation, which starts no game.
    pub prepare: bool,
}

impl<S: AsRef<OsStr> + Clone> GameArgs<S> {
    /// The arguments after the program's name. A switch that takes a value with none after it is a word as any other,
    /// as is `--prepare-shaders` past the first; `--set`, `--settings` and `--mod-tests` never are.
    pub fn read(args: &[S]) -> Self {
        let mut a = Self { image: None, romfs: None, user: None, mod_tests: None, mod_dev: false, prepare: false };
        let mut it = args.iter().enumerate().peekable();
        while let Some((i, arg)) = it.next() {
            let b = arg.as_ref().as_encoded_bytes();
            let valued = it.peek().is_some();
            match b {
                b"--romfs" | b"--user" | b"--compile-shaders" if valued => {
                    let v = it.next().map(|(_, v)| v.clone());
                    match b {
                        b"--romfs" => a.romfs = v,
                        b"--user" => a.user = v,
                        _ => {}
                    }
                }
                b"--prepare-journal" | b"--prepare-from" | b"--prepare-skip" | b"--prepare-entry-limit" if valued => {
                    it.next();
                }
                b"--trace" => {}
                b"--mod-dev" => a.mod_dev = true,
                b"--prepare-shaders" if i == 0 => a.prepare = true,
                b"--set" | b"--settings" => {
                    it.next();
                }
                b"--mod-tests" => {
                    if let Some((_, v)) = it.next() {
                        a.mod_tests = Some(v.clone());
                    }
                }
                _ if b.starts_with(b"--set=") || b.starts_with(b"--settings=") => {}
                _ if a.image.is_none() => a.image = Some(arg.clone()),
                _ => {}
            }
        }
        a
    }
}

/// The test mode's folder as the game takes it (game/crates/longshot-game/src/mod_tests.rs `start`): `--mod-tests`'s
/// value ([`GameArgs::mod_tests`]), else `env` (`HOS_MOD_TESTS`); none when that is empty or `0`, so the switch given
/// empty or `0` is off whatever `env` says.
pub fn mod_tests_folder<'a, T: AsRef<OsStr> + ?Sized>(arg: Option<&'a T>, env: Option<&'a T>) -> Option<&'a T> {
    arg.or(env).filter(|t| !matches!(t.as_ref().as_encoded_bytes(), b"" | b"0"))
}

/// Every switch of the game's command line with its value (none for one without), as the tests of each reader
/// of the command line go over them, each with and without an image.
#[doc(hidden)]
pub const SWITCHES: &[&[&str]] = &[
    &["--romfs", "r"],
    &["--user", "u"],
    &["--compile-shaders", "most"],
    &["--prepare-journal", "j"],
    &["--prepare-from", "3"],
    &["--prepare-skip", "s"],
    &["--prepare-entry-limit", "9"],
    &["--set", "a:b=1"],
    &["--settings", "f.toml"],
    &["--set=a:b=1"],
    &["--settings=f.toml"],
    &["--mod-tests", "m"],
    &["--mod-dev"],
    &["--trace"],
];

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::OsString;

    /// [`GameArgs::read`] over `args` as Windows' `String`s and as Linux's `OsString`s, the same either way.
    fn read(args: &[&str]) -> GameArgs<String> {
        let s = GameArgs::read(&args.iter().map(|a| (*a).to_owned()).collect::<Vec<String>>());
        let o = GameArgs::read(&args.iter().map(OsString::from).collect::<Vec<_>>());
        let back = |v: Option<OsString>| v.map(|v| v.into_string().unwrap());
        let o = GameArgs {
            image: back(o.image),
            romfs: back(o.romfs),
            user: back(o.user),
            mod_tests: back(o.mod_tests),
            mod_dev: o.mod_dev,
            prepare: o.prepare,
        };
        assert_eq!(s, o, "{args:?}");
        s
    }

    fn of(image: Option<&str>, romfs: Option<&str>, user: Option<&str>, mod_tests: Option<&str>) -> GameArgs<String> {
        let own = |v: Option<&str>| v.map(str::to_owned);
        GameArgs {
            image: own(image),
            romfs: own(romfs),
            user: own(user),
            mod_tests: own(mod_tests),
            mod_dev: false,
            prepare: false,
        }
    }

    #[test]
    fn the_test_mode_s_folder_is_the_switch_s_else_the_environment_s_and_off_empty_or_0() {
        assert_eq!(mod_tests_folder(Some("a"), Some("b")), Some("a"));
        assert_eq!(mod_tests_folder(None, Some("b")), Some("b"));
        for off in ["", "0"] {
            assert_eq!(mod_tests_folder(Some(off), Some("b")), None, "--mod-tests {off:?}");
            assert_eq!(mod_tests_folder(None, Some(off)), None, "HOS_MOD_TESTS={off:?}");
        }
        assert_eq!(mod_tests_folder::<str>(None, None), None);
    }

    #[test]
    fn every_switch_with_and_without_an_image() {
        for s in SWITCHES {
            let value = |name: &str| (s.len() == 2 && s[0] == name).then(|| s[1]);
            let (romfs, user, tests) = (value("--romfs"), value("--user"), value("--mod-tests"));
            let of = |image| GameArgs { mod_dev: s[0] == "--mod-dev", ..of(image, romfs, user, tests) };
            assert_eq!(read(s), of(None), "{s:?} alone");
            let mut after = s.to_vec();
            after.push("img.bin");
            assert_eq!(read(&after), of(Some("img.bin")), "{s:?}, then an image");
            let mut before = vec!["img.bin"];
            before.extend(*s);
            assert_eq!(read(&before), of(Some("img.bin")), "an image, then {s:?}");
        }
    }

    #[test]
    fn as_host_hos_main_c_reads_the_rest() {
        assert!(read(&["--prepare-shaders"]).prepare, "the preparation, first");
        let a = read(&["img.bin", "--prepare-shaders"]);
        assert!(!a.prepare && a.image.as_deref() == Some("img.bin"), "anywhere else, a word");
        assert_eq!(read(&["--trace", "--prepare-shaders"]), of(Some("--prepare-shaders"), None, None, None));
        // (a switch whose value is missing: a word, but for the settings' and the tests', which never are)
        for s in ["--romfs", "--user", "--compile-shaders", "--prepare-journal", "--prepare-entry-limit"] {
            assert_eq!(read(&[s]), of(Some(s), None, None, None), "{s} with no value");
        }
        for s in ["--set", "--settings", "--mod-tests"] {
            assert_eq!(read(&[s]), of(None, None, None, None), "{s} with no value");
        }
        assert_eq!(read(&["--romfs", "a", "--romfs", "b"]), of(None, Some("b"), None, None), "the last");
        assert_eq!(read(&["--mod-tests", "a", "--mod-tests", "b"]), of(None, None, None, Some("b")), "the last");
        // (a value that reads as a switch is the value)
        assert_eq!(read(&["--user", "--mod-tests", "m"]), of(Some("m"), None, Some("--mod-tests"), None));
        assert_eq!(read(&["--user", "--mod-dev", "m"]), of(Some("m"), None, Some("--mod-dev"), None));
        assert_eq!(read(&["--other", "img.bin"]), of(Some("--other"), None, None, None), "an unknown switch: a word");
        assert_eq!(read(&["img.bin", "x"]), of(Some("img.bin"), None, None, None), "the first word");
    }
}
