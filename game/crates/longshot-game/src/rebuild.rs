//! The menu's Restart now is the builder's: the game asks the builder that started it, over its channel
//! ([`crate::builder_link`]), to start it again (`restart`), then exits normally (`game_restart_via_builder`, asked by
//! `host/hos_close.c`). The game never starts itself. `args.build` asks for a build first: the Mods tab's changes
//! include a mod whose code waits for one (a code mod turned on, its code accepted or changed:
//! `api::loader::Loader::rebuild_needed`), or a code mod installed, removed or trusted on the Get mods page. Switching
//! a mod of patches built in behind a switch, a mod's own sites, files or scripts needs no build.

use core::ffi::c_int;

use serde_json::{Value, json};

/// The `restart` request's arguments: a build first when anything waits for one (`rebuild`, its reasons).
#[must_use]
pub fn restart_args(rebuild: &[String]) -> Value {
    json!({ "build": !rebuild.is_empty() })
}

/// Whether the builder that took a `restart` (`answer`, to the request's `asked` arguments) builds the game first:
/// its answer's `build`, else what was asked. The answer also names the builder's PID for a Windows foreground
/// handoff, with 0 used when no handoff is available. The error's text when the builder did not take the restart.
fn restart_taken(asked: &Value, answer: Result<Value, String>) -> Result<(bool, u32), String> {
    let r = answer?;
    let wanted = asked["build"].as_bool().unwrap_or(false);
    let pid = r
        .get("builder_pid")
        .and_then(Value::as_u64)
        .and_then(|pid| u32::try_from(pid).ok())
        .filter(|&pid| pid != u32::MAX) // ASFW_ANY is never a valid handoff.
        .unwrap_or(0);
    Ok((r.get("build").and_then(Value::as_bool).unwrap_or(wanted), pid))
}

/// `restart` over the run's channel ([`crate::builder_link`]).
fn ask_builder(args: &Value) -> Result<(bool, u32), String> {
    let Some(l) = crate::builder_link::link() else {
        return Err("the game has no channel to its builder".into());
    };
    if !crate::mods_store::set_mods_settled(l) {
        return Err("the builder did not answer the Mods tab's last switch".into());
    }
    restart_taken(args, l.call("restart", args.clone()).map_err(|e| e.to_string()))
}

/// 1 when the builder starts the game again (the host then exits with 0), else 0 (the host only exits). The host's
/// close of the window for a restart (`host/hos_close.c`), any thread.
#[unsafe(no_mangle)]
pub extern "C" fn game_restart_via_builder() -> c_int {
    c_int::from(restart(false).is_some())
}

/// Windows window close: -1 when refused, 0 when accepted without a foreground handoff, else the builder's PID.
#[cfg(windows)]
#[unsafe(no_mangle)]
pub extern "C" fn game_restart_window(foreground: c_int) -> i64 {
    restart(foreground != 0).map_or(-1, i64::from)
}

fn restart(foreground: bool) -> Option<u32> {
    let mut rebuild = crate::mods_host::latest(false).rebuild.clone();
    // (a code mod installed, removed or trusted on the Get mods page: the builder builds it in)
    if crate::mods_store::wants_build() {
        rebuild.push("the Get mods page's changes".into());
    }
    let mut args = restart_args(&rebuild);
    if foreground {
        args["foreground"] = json!(true);
    }
    let (build, pid) = match ask_builder(&args) {
        Ok(taken) => taken,
        Err(e) => {
            host_sys::log::info(&format!("restart: not taken: {e}"));
            return None;
        }
    };
    match build {
        true => host_sys::log::info(&format!(
            "restart: the builder builds the game ({}) and starts it again",
            rebuild.join(", ")
        )),
        false if !rebuild.is_empty() => host_sys::log::info(&format!(
            "restart: the builder starts the game again without the build it needs ({}): start it with play to \
             apply that",
            rebuild.join(", ")
        )),
        false => host_sys::log::info("restart: the builder starts the game again"),
    }
    Some(pid)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_restart_asks_a_build_only_when_something_waits_for_one() {
        assert_eq!(restart_args(&[]), json!({"build": false}));
        assert_eq!(restart_args(&["a/code".to_owned()]), json!({"build": true}));
    }

    #[test]
    fn the_builder_s_answer_says_whether_it_builds() {
        let build = json!({"build": true});
        assert_eq!(restart_taken(&build, Ok(json!({}))), Ok((true, 0)), "taken as asked");
        assert_eq!(restart_taken(&build, Ok(json!({"build": false, "builder_pid": 42}))), Ok((false, 42)));
        assert_eq!(restart_taken(&build, Ok(json!({"builder_pid": u32::MAX}))), Ok((true, 0)));
        assert_eq!(restart_taken(&json!({"build": false}), Ok(json!({}))), Ok((false, 0)));
        assert!(restart_taken(&build, Err("refused".into())).is_err(), "not taken: the game only exits");
    }
}
