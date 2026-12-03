//! Turning Sprint on saves the buttons it is given: after a restart the row reads On and the file still has the left
//! stick's press and Shift on Sprint. Nightlies from #2822 on saved the row alone, so Sprint did nothing after a restart.
//! Only the settings file is read here: what the next start has.

use api::settings::OptionsFile;
use longshot_game::options_store;
use longshot_game::settings_now::DocOptions;

#[test]
fn sprint_turned_on_is_in_the_file_with_its_buttons() {
    let game = DocOptions::from_file("", None, options_store::area_decls(), &[]);
    game.set_line("sprint", "1");
    let file: toml::Table = game.file_text().parse().expect("the settings file is TOML");
    let line = |key: &str| file.values().filter_map(toml::Value::as_table).find_map(|t| t.get(key)).cloned();
    assert_eq!(line("sprint"), Some(toml::Value::Boolean(true)), "{file:?}");
    assert_eq!(line("pad_sprint"), Some(toml::Value::Integer(7)), "the left stick's press is Sprint's: {file:?}");
    assert_eq!(line("key_sprint"), Some(toml::Value::String("16,0".to_owned())), "Shift is Sprint's: {file:?}");
    assert_eq!(line("pad_ls"), Some(toml::Value::Integer(-1)), "and no longer LS's: {file:?}");
}
