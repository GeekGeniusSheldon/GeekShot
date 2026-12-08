//! `longshot-builder runtimes import <zip | folder> [--profile <id | dir>] [--output json|text]`: the upscalers' vendor files added by hand,
//! for a PC that cannot download them (offline, or a network that does not reach GitHub): the ZIP of a vendor's
//! repository at the commit the build pins (a build that left an upscaler out names it), downloaded on any device, or
//! the folder it was unpacked into. Each pinned file in it is checked against its SHA-256 and put in the runtimes cache
//! (build_driver::runtimes::import): the one the profile's plays use (`--profile`: a launcher's id names its
//! installation's cache, as play's does), else this program's; and the next play builds the upscaler in (build_driver::play::RebuildReason::
//! Upscaler). Its answer: an `info` event, `{"files": <taken>, "ready": [<upscalers whose files are all here now>]}`, or
//! an `error` (`no_vendor_files`, `not_a_vendor_zip`). Exit status 0 done, 1 refused, 2 a command line it does not take.

use build_core::report::{Event, Reporter};
use build_driver::{Upscaler, runtimes};
use std::path::PathBuf;
use std::process::ExitCode;

/// `runtimes`' usage.
const USAGE: &str = "usage: longshot-builder runtimes import <the vendor's zip, or the folder it was unpacked into> \
                     [--profile <id | dir>] [--output json|text]";

/// `args` (after `runtimes`, `--output` taken out) read: the zip or folder to import, and the profile whose cache it
/// goes in (`--profile`), or the usage error's text.
pub fn parse(args: &[String]) -> Result<(PathBuf, Option<String>), String> {
    let (mut from, mut profile) = (None, None);
    let mut it = args.iter();
    if it.next().map(String::as_str) != Some("import") {
        return Err(USAGE.to_string());
    }
    while let Some(a) = it.next() {
        match a.as_str() {
            "--profile" => profile = Some(it.next().ok_or_else(|| USAGE.to_string())?.clone()),
            other if !other.starts_with("--") && from.is_none() => from = Some(PathBuf::from(other)),
            _ => return Err(USAGE.to_string()),
        }
    }
    Ok((from.ok_or_else(|| USAGE.to_string())?, profile))
}

/// `longshot-builder runtimes ...`: its exit status.
pub fn run(args: &[String]) -> ExitCode {
    let mut args = args.to_vec();
    let asked = match crate::output::take(&mut args) {
        Ok(a) => a,
        Err(why) => return crate::usage_error(why, false),
    };
    let json = asked == Some(crate::output::Output::Json);
    let (from, profile) = match parse(&args) {
        Ok(f) => f,
        Err(why) => return crate::usage_error(why, json),
    };
    if let Some(profile) = profile {
        let exe = std::env::current_exe().unwrap_or_default();
        match crate::play::resolve_profile(&exe, Some(&profile)) {
            // (a launcher's id: its installation's cache, as its play and build take it)
            Ok(r) => {
                if let Some((cache, _)) = &r.managed {
                    build_driver::set_flag("LONGSHOT_CACHE", &cache.to_string_lossy());
                }
            }
            Err(why) => return crate::usage_error(why, json),
        }
    }
    let o = crate::output::set_tool(asked.or(Some(crate::output::Output::Text)));
    let r = Reporter::stdout(o.format());
    let cache = build_driver::layout::cache_root(build_driver::env_os);
    match runtimes::import(&from, &cache, cfg!(windows)) {
        Ok(done) => {
            let mut fields = serde_json::Map::new();
            fields.insert("files".into(), done.files.into());
            let ready: Vec<&str> = done.ready.iter().map(|u: &Upscaler| u.name()).collect();
            fields.insert("ready".into(), ready.into());
            r.send(Event::Info { fields });
            ExitCode::SUCCESS
        }
        Err(e) => {
            r.error(&e);
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::parse;

    #[test]
    fn import_takes_one_zip_or_folder() {
        let a = |v: &[&str]| v.iter().map(|s| s.to_string()).collect::<Vec<_>>();
        assert_eq!(parse(&a(&["import", "/d/DLSS.zip"])).unwrap(), ("/d/DLSS.zip".into(), None));
        assert_eq!(
            parse(&a(&["import", "/d/DLSS.zip", "--profile", "0123"])).unwrap(),
            ("/d/DLSS.zip".into(), Some("0123".to_string()))
        );
        assert!(parse(&a(&["import", "--profile"])).is_err());
        assert!(parse(&a(&["import"])).is_err());
        assert!(parse(&a(&["import", "a", "b"])).is_err());
        assert!(parse(&a(&["export", "a"])).is_err());
        assert!(parse(&a(&["import", "--x"])).is_err());
    }
}
