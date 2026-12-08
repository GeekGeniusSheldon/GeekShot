//! `--output json|text|recomplauncher`: how every command that builds or plays speaks (docs/dev/reference/build.md,
//! "Output").
//!
//! - `json`: the events as JSON Lines on stdout (docs/dev/reference/build-events.md), for a launcher;
//! - `recomplauncher`: RecompLauncher's lines on stdout, `progress <0..1> <the step>` and `error <text>`;
//! - `text`: text for a person on stdout and stderr, never a window.
//!
//! Without `--output`, a player's run (play, `build`) shows the builder's windows ([`Output::User`]: the setup, the
//! progress window while a long build goes on, the error and crash windows) as well as the text, whenever a desktop is
//! there (Linux: `DISPLAY` or `WAYLAND_DISPLAY`) and nothing says no one is looking (`HOS_HEADLESS=1`, a job queue's
//! job: `LONGSHOT_JOB` or a `LONGSHOT_JOB_*` variable, `CI`, RecompLauncher's Big Picture mode), started from a terminal
//! or not; else `text` ([`decide`]). A tool's run (`dev`, `mod`, `fetch`, `info`, `verify`...) shows them only when
//! nobody reads the terminal either ([`set_tool`]).

pub use build_core::report::console::{child_line, error, json_requested, log, stdout};
pub use build_driver::modhook::{Output, take_output as take};

/// The output of a run asked `asked` (`--output`'s, if given): it, else the windows ([`Output::User`]) or `text` as the module's docs say.
/// `terminal`: whether a terminal reads it (always false for a player's run: [`set`]); `get`: the environment's
/// variables; `names`: their names (for the job queue's `LONGSHOT_JOB_*`); `windows`: on Windows (a desktop always
/// there).
pub fn decide(
    asked: Option<Output>,
    terminal: bool,
    get: &dyn Fn(&str) -> Option<String>,
    names: &[String],
    windows: bool,
) -> Output {
    if let Some(o) = asked {
        return o;
    }
    if !terminal && desktop(get, names, windows) { Output::User } else { Output::Text }
}

/// Whether a person may be looking at a desktop: one is there and nothing says nobody is looking (the module's docs).
pub fn desktop(get: &dyn Fn(&str) -> Option<String>, names: &[String], windows: bool) -> bool {
    let set = |k: &str| get(k).is_some_and(|v| !v.trim().is_empty());
    let display = windows || set("DISPLAY") || set("WAYLAND_DISPLAY");
    let headless = get("HOS_HEADLESS").is_some_and(|v| switch_on(&v));
    let job = names.iter().any(|n| n == "LONGSHOT_JOB" || n.starts_with("LONGSHOT_JOB_"));
    let big_picture = get("RECOMPLAUNCHER_MODE").as_deref() == Some("bigpicture");
    display && !headless && !job && !set("CI") && !big_picture
}

/// A switch's value read as the game reads its switches (gpu/vk/compat/longshot_env.h, `env_on`): off when empty, `0`,
/// `false`, `off` or `no` (any case, spaces around it not counted), on for anything else.
fn switch_on(value: &str) -> bool {
    let v = value.trim();
    !(v.is_empty() || ["0", "false", "off", "no"].iter().any(|off| v.eq_ignore_ascii_case(off)))
}

/// Whether this process may show the builder's windows with no `--output` ([`desktop`] for its environment).
pub fn desktop_here() -> bool {
    let names: Vec<String> = std::env::vars_os().map(|(k, _)| k.to_string_lossy().into_owned()).collect();
    desktop(&|k| std::env::var(k).ok(), &names, cfg!(windows))
}

/// This run's output, once decided ([`set`]; text until then).
static CHOSEN: std::sync::OnceLock<Output> = std::sync::OnceLock::new();

/// The windows chosen by no `--output` (decided, not asked), and since given up ([`headless_from_switches`]).
static ASKED: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
static WINDOWS_OFF: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

/// After the switches file is read (play: the profile's `longshot_env.txt`, `HOS_ENV_FILE`): a `HOS_HEADLESS` it turns on
/// (`get`: the switches as the builder now reads them, build_driver::env) turns the windows off for a run that chose
/// them by itself, as one in the environment does ([`decide`]). An `--output` asked for is kept.
pub fn headless_from_switches(get: &dyn Fn(&str) -> Option<String>) {
    use std::sync::atomic::Ordering;
    let now = CHOSEN.get().copied().unwrap_or(Output::Text);
    if headless_turns_off(ASKED.load(Ordering::SeqCst), now, get) {
        WINDOWS_OFF.store(true, Ordering::SeqCst);
    }
}

/// Whether the switches (`get`) turn the windows off for a run whose output is `now`, `asked` with `--output` or not:
/// only windows chosen by itself, by a `HOS_HEADLESS` that is on.
fn headless_turns_off(asked: bool, now: Output, get: &dyn Fn(&str) -> Option<String>) -> bool {
    !asked && now == Output::User && get("HOS_HEADLESS").is_some_and(|v| switch_on(&v))
}

fn chosen_now(asked: Option<Output>, terminal: bool) -> Output {
    ASKED.store(asked.is_some(), std::sync::atomic::Ordering::SeqCst);
    let names: Vec<String> = std::env::vars_os().map(|(k, _)| k.to_string_lossy().into_owned()).collect();
    let o = decide(asked, terminal, &|k| std::env::var(k).ok(), &names, cfg!(windows));
    let o = *CHOSEN.get_or_init(|| o);
    build_core::report::console::set_json(o == Output::Json);
    o
}

/// A player's run's output decided (play, `build`): `asked`, else the windows wherever a person may be looking, from a
/// terminal too.
pub fn set(asked: Option<Output>) -> Output {
    chosen_now(asked, false)
}

/// A tool's run's output decided (`dev`, `mod`, `fetch`, `info`, `verify`...): `asked`, else the windows only when no
/// terminal reads stderr either.
pub fn set_tool(asked: Option<Output>) -> Output {
    use std::io::IsTerminal;
    chosen_now(asked, std::io::stderr().is_terminal())
}

/// This run's output ([`set`]'s; text before it).
pub fn chosen() -> Output {
    match CHOSEN.get().copied().unwrap_or(Output::Text) {
        Output::User if WINDOWS_OFF.load(std::sync::atomic::Ordering::SeqCst) => Output::Text,
        o => o,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use build_core::report::Format;

    fn env(vars: &'static [(&'static str, &'static str)]) -> (impl Fn(&str) -> Option<String>, Vec<String>) {
        (
            move |k: &str| vars.iter().find(|(n, _)| *n == k).map(|(_, v)| v.to_string()),
            vars.iter().map(|(n, _)| n.to_string()).collect(),
        )
    }

    #[test]
    fn the_output_asked_or_user_only_when_a_person_is_there_to_see_it() {
        let d = |asked, terminal, vars: &'static [(&'static str, &'static str)], windows| {
            let (get, names) = env(vars);
            decide(asked, terminal, &get, &names, windows)
        };
        let desktop: &[(&str, &str)] = &[("DISPLAY", ":0")];
        // (asked: as asked, whatever else)
        for o in [Output::Json, Output::Text, Output::User, Output::RecompLauncher] {
            assert_eq!(d(Some(o), true, &[("CI", "1")], false), o);
        }
        // (started from a desktop's icon or a launcher that asks nothing: user)
        assert_eq!(d(None, false, desktop, false), Output::User);
        assert_eq!(d(None, false, &[("WAYLAND_DISPLAY", "wayland-0")], false), Output::User);
        assert_eq!(d(None, false, &[], true), Output::User, "Windows: a desktop always");
        // (else text: a terminal, no display, headless, a queue's job, CI, Big Picture)
        assert_eq!(d(None, true, desktop, false), Output::Text, "a terminal reads it");
        assert_eq!(d(None, false, &[], false), Output::Text, "no display");
        assert_eq!(d(None, false, &[("DISPLAY", "")], false), Output::Text);
        assert_eq!(d(None, false, &[("DISPLAY", ":0"), ("HOS_HEADLESS", "1")], false), Output::Text);
        // (HOS_HEADLESS read as the game reads it: on, true, any value; 0, off, false, no and empty are off)
        let headless = |v: &'static str| -> &'static [(&'static str, &'static str)] {
            Box::leak(vec![("DISPLAY", ":0"), ("HOS_HEADLESS", v)].into_boxed_slice())
        };
        for on in ["on", "true", "TRUE", " yes ", "2"] {
            assert_eq!(d(None, false, headless(on), false), Output::Text, "{on:?}");
        }
        for off in ["0", "off", "False", " no ", ""] {
            assert_eq!(d(None, false, headless(off), false), Output::User, "{off:?}");
        }
        // (a player's run takes no terminal into account (set), a tool's does (set_tool): the same environment)
        assert_eq!(d(None, false, desktop, false), Output::User, "a player's run, from a terminal too");
        assert_eq!(d(None, false, &[("DISPLAY", ":0"), ("LONGSHOT_JOB", "x")], false), Output::Text);
        assert_eq!(d(None, false, &[("DISPLAY", ":0"), ("LONGSHOT_JOB_MODE", "shared")], false), Output::Text);
        assert_eq!(d(None, false, &[("DISPLAY", ":0"), ("LONGSHOT_JOBS", "8")], false), Output::User, "the compilers'");
        assert_eq!(d(None, false, &[("DISPLAY", ":0"), ("CI", "true")], false), Output::Text);
        assert_eq!(d(None, false, &[("RECOMPLAUNCHER_MODE", "bigpicture")], true), Output::Text);
        assert_eq!(d(None, false, &[("RECOMPLAUNCHER_MODE", "desktop")], true), Output::User);
    }

    #[test]
    fn headless_in_the_switches_file_turns_the_windows_off_unless_asked() {
        let file = |v: &'static str| move |k: &str| (k == "HOS_HEADLESS").then(|| v.to_string());
        // (the windows chosen by itself: off in the file keeps them, on moves to text)
        assert!(!headless_turns_off(false, Output::User, &file("off")));
        assert!(!headless_turns_off(false, Output::User, &file("0")));
        assert!(headless_turns_off(false, Output::User, &file("1")));
        assert!(headless_turns_off(false, Output::User, &file("on")));
        // (asked for: kept, the file's switch on or not)
        assert!(!headless_turns_off(true, Output::User, &file("1")));
        // (text already: nothing to turn off)
        assert!(!headless_turns_off(false, Output::Text, &file("1")));
    }

    #[test]
    fn each_output_s_format_and_windows() {
        assert_eq!((Output::Json.format(), Output::Json.windows()), (Format::Json, false));
        assert_eq!((Output::RecompLauncher.format(), Output::RecompLauncher.windows()), (Format::Lines, false));
        assert_eq!((Output::Text.format(), Output::Text.windows()), (Format::Text, false));
        assert_eq!((Output::User.format(), Output::User.windows()), (Format::Text, true));
        assert!(Output::parse("JSON").is_err() && Output::parse("lines").is_err());
    }

    #[test]
    fn output_is_taken_out_before_a_double_dash() {
        let w = |s: &str| s.split_whitespace().map(String::from).collect::<Vec<_>>();
        let mut a = w("build --game g --output json --out o");
        assert_eq!(take(&mut a), Ok(Some(Output::Json)));
        assert_eq!(a, w("build --game g --out o"));
        let mut a = w("--output=text -w");
        assert_eq!(take(&mut a), Ok(Some(Output::Text)));
        assert_eq!(a, w("-w"));
        assert_eq!(take(&mut w("--output user")), Ok(Some(Output::User)), "a launcher's shortcut names it");
        let mut a = w("build --output=json -- --output json");
        assert!(json_requested(&a));
        assert_eq!(take(&mut a), Ok(Some(Output::Json)));
        assert_eq!(a, w("build -- --output json"));
        assert!(!json_requested(&a));
        let mut a = w("-- --output json");
        assert_eq!(take(&mut a), Ok(None), "the game's");
        assert!(take(&mut w("--output")).is_err());
        assert!(take(&mut w("--output -- x")).is_err());
        assert!(take(&mut w("--output xml")).is_err());
    }
}
