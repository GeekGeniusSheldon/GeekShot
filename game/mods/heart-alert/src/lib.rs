//! Gameplay's low-health warning toggle.
pub mod hooks;

use std::sync::atomic::Ordering;

use api::journal::Live;
use api::mods::{Mod, ModCx, ModError};
use hooks::DISABLED;

const KEY: &str = "disable_low_health_warning";

#[derive(Debug)]
struct HeartAlert;

fn publish(cx: &mut ModCx<'_>) {
    DISABLED.store(cx.settings().get_bool(KEY).unwrap_or(false), Ordering::Relaxed);
}

impl Mod for HeartAlert {
    fn start(&mut self, cx: &mut ModCx<'_>) -> Result<(), ModError> {
        publish(cx);
        cx.journal().live(Live {
            what: "low-health warning at player.heartAlert".into(),
            undo: Box::new(|_, _| DISABLED.store(false, Ordering::Relaxed)),
        });
        Ok(())
    }

    fn setting_changed(&mut self, cx: &mut ModCx<'_>, key: &str) {
        if key == KEY {
            publish(cx);
        }
    }
}

api::native_mod!(HeartAlert, keys: [KEY]);

#[cfg(test)]
mod tests {
    use std::sync::Arc;

    use api::ModId;
    use api::disk::MemDisk;
    use api::perms::Grants;
    use api::services::Services;
    use api::settings::SettingValue;
    use game_sites::{Handler, MainThread, SiteId};

    use super::*;

    #[test]
    fn the_pulse_follows_the_live_setting_and_returns_on_stop() {
        host_sys::fake::reset();
        let main = MainThread::for_tests();
        let mut services = Services::for_tests(Arc::new(MemDisk::new()));
        let m = manifest();
        assert_eq!(m.settings[0].renamed_from, ["disable_low_health_audio"]);
        let id = ModId::new("system/heart-alert");
        let version = api::manifest::Version::parse(&m.version, false).unwrap();
        services.settings.get_mut().declare_native(id.as_str(), version, &m.settings);
        let (name, callback) = hooks::ENGINE_CALLBACKS[0];
        let site = SiteId::by_name(name).unwrap();
        assert!(site.is_outcome());
        let pulse = || Handler::Fn(callback).run_for_test(site, &mut host_sys::Ctx::zeroed());
        let mut warning = new();
        {
            let mut cx = services.cx(&main, &id, Grants::default());
            warning.start(&mut cx).unwrap();
            assert_eq!(pulse(), 0, "the game's warning plays by default");
            for disabled in [true, false, true] {
                cx.settings().set(KEY, &SettingValue::Bool(disabled)).unwrap();
                warning.setting_changed(&mut cx, KEY);
                assert_eq!(pulse(), i32::from(disabled));
            }
            warning.stop(&mut cx);
        }
        services.mod_stopped(&main, &id);
        assert_eq!(pulse(), 0);
    }
}
