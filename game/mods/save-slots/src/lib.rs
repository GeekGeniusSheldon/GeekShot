//! Save slots, a system mod: more manual saves and a set number of autosaves, each picked or overwritten in the game's
//! own save list.
//!
//! - [`config`]: the run, fixed when the game makes its caption manager as it boots: 50 slots a quest when the mod loads,
//!   the autosave setting as the options file holds it; the game's own otherwise.
//! - [`files`]: which folder each slot is, normal and Master Quest kept apart past the game's 6.
//! - [`slots`]: the caption manager made for N slots, the two slot choosers' glue, a saved slot's caption refreshed, the
//!   save cards' captures re-armed.
//! - [`choose`]: the choosers themselves, pure, the game's own answer at 6 slots.
//! - [`menu`]: Pause > Save's list in place of the confirm, its entries, the New Save prompt (X) and Back (B).
//! - [`pin`]: the list's background kept in place as the cards scroll.
//! - [`newsave`]: Save as New on the pause menu's System tab (its prompt, X).
//! - [`hooks`]: what runs at each site.
//!
//! Which of the game's functions each site touches, and why: the README beside `mod.toml`.

pub mod choose;
pub mod config;
pub mod files;
pub mod hooks;
pub mod layout;
pub mod log;
pub mod menu;
pub mod newsave;
pub mod pin;
pub mod slots;
pub mod switch;

use api::journal::Live;
use api::mods::{Mod, ModCx, ModError};
use game_sites::{Handler, SiteId, chain};

pub use config::ID;

/// Save slots: its handlers on while it runs.
#[derive(Debug)]
pub struct SaveSlots;

impl Mod for SaveSlots {
    fn start(&mut self, cx: &mut ModCx<'_>) -> Result<(), ModError> {
        cx.api.require(api::bindings::Permission::HooksUnsafe)?;
        for &(site, f, priority, with_slots) in hooks::HANDLERS {
            if with_slots && !config::on() {
                continue; // (the game's own slots this run: not on a hot site for nothing)
            }
            let Some(id) = SiteId::by_name(site) else {
                log::say(format!("save slots: this build has no hook site {site}: the save list stays the game's"));
                continue;
            };
            let handle = chain::add(id, priority, Handler::Fn(f))
                .map_err(|e| ModError::Refused(format!("the save slots' handler on {site}: {e}")))?;
            cx.journal().live(Live {
                what: format!("the save slots' handler on {site}"),
                undo: Box::new(move |_, _| {
                    chain::remove(handle);
                }),
            });
        }
        config::set_running(true);
        cx.journal().live(Live {
            what: "the save list in place of the confirm".to_owned(),
            undo: Box::new(|_, _| config::set_running(false)),
        });
        // (the save list's third prompt: its overlay's layout gets a third guide slot; a layout built already keeps it)
        game_core::layouts::add_part_copy(menu::THIRD_GUIDE);
        cx.journal().live(Live {
            what: "the system overlay's third guide slot".to_owned(),
            undo: Box::new(|_, _| game_core::layouts::remove_part_copy(menu::THIRD_GUIDE)),
        });
        Ok(())
    }
}

api::native_mod!(SaveSlots, keys: [config::AUTOSAVES]);

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn its_manifest_names_its_sites_and_rows() {
        let m = manifest();
        assert_eq!(m.id, ID);
        assert_eq!(m.permissions.as_ref(), ["hooks.unsafe"]);
        let mut handled: Vec<&str> = hooks::HANDLERS.iter().map(|(s, ..)| *s).collect();
        let mut listed: Vec<&str> = m.sites.iter().map(AsRef::as_ref).collect();
        handled.sort_unstable();
        handled.dedup();
        listed.sort_unstable();
        assert_eq!(listed, handled, "the manifest's sites are its handlers' (a site with two handlers once)");
        let keys: Vec<&str> = m.settings.iter().map(|s| s.key.as_ref()).collect();
        assert_eq!(keys, [config::AUTOSAVES]);
        assert_eq!(m.enabled, api::mods::Enabled::Always);
    }

    #[test]
    fn no_site_is_both_an_engine_callback_and_a_handler() {
        for (s, _) in hooks::ENGINE_CALLBACKS {
            assert!(!hooks::HANDLERS.iter().any(|(h, ..)| h == s), "{s}");
        }
        assert_eq!(hooks::ENGINE_CALLBACKS.len() + hooks::HANDLERS.len(), 28, "its 24 sites and 4 of the core's");
    }

    /// #3509: the game makes a record's "CaptionData" heap only while its own parent has room (its first 13 records),
    /// so a save in any other is a blank card that cannot be loaded. The mod makes the missing heaps through these
    /// two sites: one at each record's creation, one as a record whose save loads gets one first.
    #[test]
    fn the_missing_caption_heaps_have_a_site_each() {
        for site in ["save.captionHeap", "save.captionHeapLoad"] {
            assert!(
                hooks::ENGINE_CALLBACKS.iter().any(|(s, _)| *s == site),
                "{site}: without it the records past the game's heap room stay blank (#3509)"
            );
        }
    }
}
