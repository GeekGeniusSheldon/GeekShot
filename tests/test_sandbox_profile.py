"""Game-free: a launcher profile's folder (LONGSHOT_PROFILE=<p>, docs/dev/reference/profiles.md) is granted to the confined
game as the profile needs it and no more: its mods/ read, its saves/ save tree written (save/, save-work/, modstore/, the
folder itself listed), its settings/ folder read alone (the builder writes its file, the channel's settings_write), its
profile.json read alone (the builder writes it: set_mods), its trust.json read alone (the builder
writes it), and nothing else of <p>.

The game's loader reads the profile's profile.json, trust.json and mods/ from LONGSHOT_PROFILE alone
(game/crates/api/src/loader), and so does the sandbox (builder/crates/build-core/src/sandbox_linux.rs, and
sandbox_windows/gather.rs: profile_part, as host/longshot_profile.h), with each development mod's folder
(LONGSHOT_DEV_MODS) read; the host chooses the settings file and the save folder from LONGSHOT_PROFILE (host/options_path.c,
host/nn_fs.c), and the builder makes the same choice before it starts the game (build_core::settings_folder). This checks
both halves:

- the sources: the profile's names (launcher-profile's, profile-mods', the loader's trust file) are the ones the sandbox
  grants; both sandboxes take the list, the trust file and mods/ from the profile and read the development mods; the
  settings file's and the save folder's choices take the profile's settings.ini and saves/ from longshot_profile.h, and
  both come before the sandbox, which grants what they chose (hos_options_file, hos_save_dir_chosen);
- the plans: Linux's rules are the builder's (build_core::sandbox_linux), whose unit test the_input_for_a_played_game
  checks the above, which this reads; Windows' plan is the builder's (build_core::sandbox_windows::plan), and its unit
  test a_profile_is_granted_what_it_needs_and_no_more checks the same table (cargo test -p build-core), which this reads.

    python -I -B tests/test_sandbox_profile.py
"""
import argparse
import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]

def check(cond, why):
    if not cond:
        raise SystemExit("FAIL: " + why)


def test_sources():
    lib = (ROOT / "game/crates/profile-mods/src/lib.rs").read_text(encoding="utf-8")
    consts = dict(re.findall(r'pub const (\w+): &str = "([^"]*)";', lib))
    base = (ROOT / "builder/crates/launcher-profile/src/lib.rs").read_text(encoding="utf-8")
    consts.update(re.findall(r'pub const (\w+): &str = "([^"]*)";', base))
    check(consts.get("FILE") == "profile.json" and consts.get("TRUST") == "trust.json" and consts.get("MODS") == "mods"
          and consts.get("SETTINGS") == "settings.toml"
          and consts.get("SETTINGS_OLD") == "settings.ini" and consts.get("SAVES") == "saves",
          "the profile's list, trust file, mods, settings and saves: %s" % consts)
    check('pub const FILE: &str = "trust.json";' in (ROOT / "game/crates/api/src/loader/trust.rs").read_text(encoding="utf-8"),
          "the game's trust file is no longer the profile's trust.json")
    # (Linux: the builder confines the game, build_core::sandbox_linux gather; host/sandbox_linux.c adds seccomp alone)
    rust = (ROOT / "builder/crates/build-core/src/sandbox_linux.rs").read_text(encoding="utf-8")
    for part in ("profile.json", "trust.json", "mods"):
        check('part("%s")' % part in rust, "the builder's Linux confinement no longer takes the profile's %s" % part)
    check('"LONGSHOT_DEV_MODS"' in rust and '"HOS_SYSTEM_MODS_DIR"' in rust,
          "the builder's Linux confinement no longer reads the development mods' or the system mods' folders")
    # (Windows: the builder's plan, build_core::sandbox_windows gather.rs, as the game would find each)
    win = (ROOT / "builder/crates/build-core/src/sandbox_windows/gather.rs").read_text(encoding="utf-8")
    for part in ("profile.json", "trust.json", "mods"):
        check('profile_part(&env, "%s", &cwd)' % part in win, "the builder's Windows plan no longer takes the profile's %s" % part)
    check('let dev_list = env.get("LONGSHOT_DEV_MODS");' in win and "dev_mods," in win, "the builder's Windows plan no longer reads the development mods' folders")
    check("settings_folder_of(&options)" in win and "crate::settings_folder::choose(" in win,
          "the builder's Windows plan no longer grants the settings' own folder the game chooses")
    check("let save_dir = saves_of(&env);" in win and "save_dir," in win,
          "the builder's Windows plan no longer grants the profile's saves folder")
    check("HOS_MODS" not in win and "-trust.json" not in win, "the Windows plan reads a list or trust file of before profiles")
    check("longshot_profile_settings(getenv(LONGSHOT_PROFILE)" in (ROOT / "host/options_path.c").read_text(encoding="utf-8"),
          "host/options_path.c no longer takes the profile's settings.ini")
    check("longshot_profile_saves(getenv(LONGSHOT_PROFILE)" in (ROOT / "host/nn_fs.c").read_text(encoding="utf-8"),
          "host/nn_fs.c no longer takes the profile's saves/")
    main = (ROOT / "host/hos_main.c").read_text(encoding="utf-8")
    for body in (main[main.rindex("int main(int argc, char **argv) {"):], main[main.index("static int game_main("):]):
        sandbox = body.index("hos_sandbox_start(argc, argv)")
        check(body.index("game_start_args(argc, argv)") < sandbox and
              body.index("game_start_args(argc, argv)") < body.index("hos_options_choose()"),
              "game_start_args (the test mode's switches) no longer comes before the settings file and the sandbox")
        check(body.index("hos_options_choose()") < sandbox and body.index("hos_save_dir_choose()") < sandbox,
              "the settings file and the save folder are no longer chosen before the sandbox grants them")


def test_linux():
    """Linux's rules for a profile are the builder's (build_core::sandbox_linux rules): its saves' folders written, and its
    unit test the_input_for_a_played_game checks the rest (cargo test -p build-core), which this reads"""
    src = (ROOT / "builder/crates/build-core/src/sandbox_linux.rs").read_text(encoding="utf-8")
    saves = set(re.findall(r'r\.add_in\(Some\(s\), b"([^"]+)", RW,', src))
    check(saves == {"save", "save-work", "modstore"}, "Linux: the profile's saves/ grants are %s" % sorted(saves))
    check('r.add_p(Some(s), FS_READ_DIR, "the save folder' in src, "Linux: the profile's saves/ itself no longer listed alone")
    test = src[src.index("fn the_input_for_a_played_game()"):]
    test = test[:test.index("\n    }\n")]
    for want in ('i.read_only.contains(&profile.join("profile.json"))', 'i.read_only.contains(&profile.join("trust.json"))',
                 '!i.writable.contains(&profile.join("settings"))', '!allows(&r, &format!("{}/trust.json", profile.display()), W)',
                 '!allows(&r, &format!("{}/settings/settings.toml", profile.display()), W)'):
        check(want in test, "Linux: the builder's test no longer checks %s" % want)
    return len(saves) + 4


def test_windows():
    """The Windows plan's table of a profile's grants: the builder's unit test, read (its rules are run by cargo test)"""
    src = (ROOT / "builder/crates/build-core/src/sandbox_windows/plan.rs").read_text(encoding="utf-8")
    test = src[src.index("fn a_profile_is_granted_what_it_needs_and_no_more()"):]
    test = test[:test.index("\n    }\n")]
    want = {"\\saves": "file-read", "\\saves\\save": "write", "\\saves\\save-work": "write", "\\saves\\modstore": "write",
            "\\settings": "read", "\\profile.json": "file-read", "\\trust.json": "file-read", "\\mods": "read"}
    found = dict(re.findall(r'\(r"([^"]+)"(?:\.to_owned\(\)|\.into\(\)), "([a-z-]+)"\)', test))
    check(found == want, "Windows: the builder's test of a profile's grants holds %s, not %s" % (found, want))
    check("assert_eq!(mine, want" in test and "p.dropped.is_empty()" in test,
          "Windows: the builder's test no longer compares the profile's whole grants")
    return len(found)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    test_sources()
    n = test_linux() + test_windows()
    print("PASS: a launcher profile's folder: %d grants on Linux and Windows, exactly the profile's; the parts the "
          "loader reads are the ones the sandbox grants" % n)


if __name__ == "__main__":
    main()
