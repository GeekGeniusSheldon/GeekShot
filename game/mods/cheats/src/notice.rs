//! What the mod says on screen, in the menu's language: the mod's `strings/`, built in (a native mod has no folder at
//! run time). Keyed by the English, which a language without the text shows.

use std::collections::BTreeMap;

use api::services::i18n::{Strings, menu_lang, parse};

/// No-clip flight switched on.
pub const FLIGHT_ON: &str = "No-clip flight on";
/// No-clip flight switched off.
pub const FLIGHT_OFF: &str = "No-clip flight off";

const FILES: [(&str, &str); 13] = [
    ("de", include_str!("../strings/de.json")),
    ("es", include_str!("../strings/es.json")),
    ("es-419", include_str!("../strings/es-419.json")),
    ("fr", include_str!("../strings/fr.json")),
    ("it", include_str!("../strings/it.json")),
    ("ja", include_str!("../strings/ja.json")),
    ("ko", include_str!("../strings/ko.json")),
    ("nl", include_str!("../strings/nl.json")),
    ("pl", include_str!("../strings/pl.json")),
    ("pt-BR", include_str!("../strings/pt-BR.json")),
    ("ru", include_str!("../strings/ru.json")),
    ("zh-Hans", include_str!("../strings/zh-Hans.json")),
    ("zh-Hant", include_str!("../strings/zh-Hant.json")),
];

/// `english` in `lang`, or `english` itself.
#[must_use]
pub fn text_in(lang: &str, english: &str) -> String {
    let langs: BTreeMap<_, _> =
        FILES.iter().filter_map(|(code, file)| Some(((*code).to_owned(), parse(file.as_bytes()).ok()?))).collect();
    Strings { langs }.lookup(lang, english).unwrap_or(english).to_owned()
}

/// `english` in the menu's language.
#[must_use]
pub fn text(english: &str) -> String {
    text_in(&menu_lang(), english)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_file_reads_and_has_both_texts() {
        for (code, _) in FILES {
            for english in [FLIGHT_ON, FLIGHT_OFF] {
                assert_ne!(text_in(code, english), english, "{code}");
            }
        }
        assert_eq!(text_in("en", FLIGHT_ON), FLIGHT_ON);
    }
}
