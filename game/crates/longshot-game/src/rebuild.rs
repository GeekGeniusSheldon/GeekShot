//! A restart that needs a build: the Mods tab's changes include a mod whose code waits for one (a code mod turned on,
//! its code accepted or changed: `api::loader::Loader::rebuild_needed`). The menu's Restart now then asks the builder
//! that started the game, over its channel (`restart_to_apply`, [`crate::builder_link`]), to build it again and start it,
//! and the game exits normally (`game_restart_via_builder`, asked by `host/hos_relaunch.c`). With no channel (the game
//! was not started by a builder) the game starts itself again as before, and the Mods tab says the code waits for a
//! restart from the builder. Switching a mod of patches built in behind a switch, a mod's own sites, files or scripts
//! needs no build: such a restart starts the game again as before.

use core::ffi::c_int;

/// Whether a restart asked now goes through the builder: mods `rebuild` wait for a build (or, on Windows or in a run
/// the sandbox holds (`sandboxed`), always: the builder alone starts the game in its AppContainer with its pipes, and
/// a sandboxed game starts no process, Linux's seccomp refusing it `execve`) and `ask` (the builder's `restart_to_apply` over the channel) was answered yes. `ask` is not called when
/// it need not be.
pub fn restart_via_builder(rebuild: &[String], sandboxed: bool, ask: impl FnOnce() -> bool) -> bool {
    (cfg!(windows) || sandboxed || !rebuild.is_empty()) && ask()
}

/// `restart_to_apply` over the run's channel ([`crate::builder_link`]), else over the host's (a channel no client
/// took): whether the builder said yes.
fn ask_builder() -> bool {
    match crate::builder_link::link() {
        Some(l) if !crate::mods_store::set_mods_settled(l) => {
            host_sys::log::info(
                "mods: the builder did not answer the Mods tab's last switch: the restart is not asked",
            );
            false
        }
        Some(l) => match l.call("restart_to_apply", serde_json::json!({})) {
            Ok(_) => true,
            Err(e) => {
                host_sys::log::info(&format!("mods: the builder did not take the restart: {e}"));
                false
            }
        },
        None => host_sys::builder::restart_to_apply(),
    }
}

/// 1 when the builder builds and starts the game again (the host then exits with 0), else 0 (the host starts the game
/// again as before). The host's close of the window for a restart (`host/hos_relaunch.c`), any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_restart_via_builder() -> c_int {
    let mut rebuild = crate::mods_host::latest(false).rebuild.clone();
    // (a code mod installed, removed or trusted on the Get mods page: the builder builds it in)
    if crate::mods_store::wants_build() {
        rebuild.push("the Get mods page's changes".into());
    }
    let via = restart_via_builder(&rebuild, host_sys::builder::sandboxed(), ask_builder);
    if via && rebuild.is_empty() {
        host_sys::log::info("restart: the builder starts the game again (in its sandbox)");
    } else if via {
        host_sys::log::info(&format!(
            "mods: the restart needs a build ({}): the builder builds the game and starts it again",
            rebuild.join(", ")
        ));
    } else if !rebuild.is_empty() {
        host_sys::log::info(&format!(
            "mods: the restart needs a build ({}), and no builder's channel took it: started again as it is",
            rebuild.join(", ")
        ));
    }
    c_int::from(via)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_restart_goes_through_the_builder_only_when_a_build_is_needed_and_its_channel_takes_it() {
        let code = vec!["a/code".to_owned()];
        host_sys::fake::reset();
        host_sys::fake::set_builder_channel(Some(true));
        assert!(restart_via_builder(&code, false, host_sys::builder::restart_to_apply));
        assert_eq!(host_sys::fake::builder_ops(), ["restart_to_apply"]);
        if cfg!(windows) {
            assert!(
                restart_via_builder(&[], false, host_sys::builder::restart_to_apply),
                "Windows: always the builder's"
            );
            assert_eq!(host_sys::fake::builder_ops().len(), 2);
        } else {
            assert!(
                !restart_via_builder(&[], false, host_sys::builder::restart_to_apply),
                "switches, sites, files: no build"
            );
            assert_eq!(host_sys::fake::builder_ops().len(), 1, "nothing asked when no build is needed");
        }
        let asked = host_sys::fake::builder_ops().len();
        assert!(restart_via_builder(&[], true, host_sys::builder::restart_to_apply), "sandboxed: always the builder's");
        assert_eq!(host_sys::fake::builder_ops().len(), asked + 1, "asked when sandboxed with no build needed");
        host_sys::fake::set_builder_channel(Some(false));
        assert!(
            !restart_via_builder(&code, false, host_sys::builder::restart_to_apply),
            "the builder said no: as before"
        );
        host_sys::fake::set_builder_channel(None);
        assert!(
            !restart_via_builder(&code, false, host_sys::builder::restart_to_apply),
            "no channel: started again as before"
        );
        host_sys::fake::reset();
    }
}
