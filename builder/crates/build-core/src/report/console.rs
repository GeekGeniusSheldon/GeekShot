//! A command's own answers outside a build's reporter (`longshot-builder`'s `dev` commands and its notices, and
//! `longshot-packager`): printed as they are, or with `--output json` ([`set_json`]) said as `log` events on stdout, a
//! child program's output among them, so a reader of the JSON Lines gets nothing else.

use super::{Diagnostics, Event, Format, Reporter};
use std::sync::OnceLock;
use tracing_subscriber::{filter::Targets, prelude::*};

/// The tracing target of what is said here.
pub const TARGET: &str = "longshot::console";

/// The targets of build_core's lines about the game's pads and the controllers the builder's drivers read (`pads:`,
/// `switch2:`, `gamecube:`), said while the game plays: written by [`init`]'s sink as text on standard error, with
/// `--output json` too, which the builder's relay copies into the game's `longshot_log.txt` (crate::game_log::
/// StderrTee), the log a player sends. build_core's other lines are not written.
pub const PLAY: [&str; 3] = [crate::pads::TARGET, "build_core::switch2", "build_core::gamecube"];

/// Whether this run speaks JSON, once decided.
static JSON: OnceLock<bool> = OnceLock::new();

/// This run's output decided: JSON Lines, or text. The first call's holds.
pub fn set_json(json: bool) {
    let _ = JSON.set(json);
}

/// Whether this run speaks JSON ([`set_json`]'s; not before it).
pub fn json() -> bool {
    JSON.get().copied().unwrap_or(false)
}

/// The program's sink for its diagnostics, set once, first thing: those of target `own` (the program's crate) and of
/// this module, as events with JSON, else as `<name>: <text>` on stderr; those of [`PLAY`]'s targets as `<name>: <text>`
/// on stderr either way (while the game plays, its log's).
pub fn init(name: &'static str, own: &'static str) {
    let events = Reporter::stdout(Format::Json);
    let sink = Diagnostics(move |event| {
        if json() {
            events.send(event);
        } else if let Event::Log { text, .. } = event {
            eprintln!("{name}: {text}");
        }
    });
    let wanted = Targets::new().with_target(own, tracing::Level::INFO).with_target(TARGET, tracing::Level::INFO);
    let play = Diagnostics(move |event| {
        if let Event::Log { text, .. } = event {
            eprintln!("{name}: {text}");
        }
    });
    let play_wanted = PLAY.iter().fold(Targets::new(), |t, target| t.with_target(*target, tracing::Level::INFO));
    tracing_subscriber::registry().with(sink.with_filter(wanted)).with(play.with_filter(play_wanted)).init();
}

/// Whether the command requested JSON, including when another argument could not be parsed.
pub fn json_requested(args: &[String]) -> bool {
    let end = args.iter().position(|arg| arg == "--").unwrap_or(args.len());
    args[..end].iter().any(|arg| arg == "--output=json")
        || args[..end].windows(2).any(|pair| pair[0] == "--output" && pair[1] == "json")
}

/// A diagnostic, formatted consistently with the selected output.
pub fn log(text: impl Into<String>) {
    let text = text.into();
    tracing::info!(target: TARGET, "{text}");
}

/// A line of a command's answer: on stdout, or a `log` event.
pub fn stdout(text: std::fmt::Arguments<'_>) {
    if json() {
        log(text.to_string());
    } else {
        println!("{text}");
    }
}

/// A command's error: on stderr, or a `log` event of level `ERROR`.
pub fn error(text: std::fmt::Arguments<'_>) {
    if json() {
        tracing::error!(target: TARGET, code = "command_error", "{text}");
    } else {
        eprintln!("{text}");
    }
}

/// Child diagnostics share the launcher's line format, including the originating stream.
pub fn child_line(source: &'static str, stream: &'static str, bytes: &[u8]) {
    let text = String::from_utf8_lossy(bytes);
    let code = if source == "game" { "game_output" } else { "tool_output" };
    tracing::info!(target: TARGET, code, source, stream, "{}", text.trim_end_matches('\r'));
}

/// A finished child's output passed on: as it was, or with JSON a `log` event a line.
pub fn tool_output(output: &std::process::Output) {
    use std::io::Write;
    if json() {
        for (stream, bytes) in [("stdout", &output.stdout), ("stderr", &output.stderr)] {
            for line in bytes.split(|b| *b == b'\n').filter(|line| !line.is_empty()) {
                child_line("tool", stream, line);
            }
        }
    } else {
        let _ = std::io::stdout().write_all(&output.stdout);
        let _ = std::io::stderr().write_all(&output.stderr);
    }
}

/// A child run to its end, its output the program's own, or with JSON said a `log` event a line as it comes.
pub fn tool_status(command: &mut std::process::Command) -> std::io::Result<std::process::ExitStatus> {
    if !json() {
        return crate::child::status(command);
    }
    use std::io::{BufRead, BufReader};
    use std::process::Stdio;

    let mut child = crate::child::spawn(command.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped()))?;
    fn drain(reader: impl std::io::Read, stream: &'static str) -> std::io::Result<()> {
        for line in BufReader::new(reader).split(b'\n') {
            child_line("tool", stream, &line?);
        }
        Ok(())
    }
    let stdout = child.stdout.take().expect("piped");
    let stderr = child.stderr.take().expect("piped");
    std::thread::scope(|scope| {
        let err = scope.spawn(|| drain(stderr, "stderr"));
        let out = drain(stdout, "stdout");
        let status = child.wait();
        err.join().expect("stderr reader")?;
        out?;
        status
    })
}

#[cfg(test)]
mod tests {
    use std::path::Path;

    /// The variable that makes [`play_lines_child`] run: the folder of its game log.
    const CHILD: &str = "BUILD_CORE_TEST_PLAY_LINES";

    /// Not a test alone: [`the_pads_and_controller_lines_reach_the_games_log`] starts this test's program on it, with
    /// [`CHILD`], as a builder would be while the game plays: the program's sink set, its standard error relayed into
    /// the game's log (crate::game_log::StderrTee), a line of the program's own, and lines said with the targets the pads and the controllers'
    /// drivers say theirs with (build_core::pads, build_core::switch2, build_core::gamecube) and one other of
    /// build_core's.
    #[test]
    #[ignore = "a helper: the_pads_and_controller_lines_reach_the_games_log runs it"]
    fn play_lines_child() {
        let Some(dir) = std::env::var_os(CHILD) else { return };
        let dir = Path::new(&dir);
        super::set_json(std::env::var_os("BUILD_CORE_TEST_JSON").is_some());
        super::init("longshot", "longshot_builder");
        let log = std::fs::File::create(dir.join(crate::game_log::NAME)).unwrap();
        let tee = crate::game_log::StderrTee::new(Some(log), &dir.join("tails"), true, Box::new(|l| l.to_vec()))
            .expect("the relay");
        tracing::info!(target: super::TARGET, "the program's own line");
        tracing::warn!(target: "build_core::pads", "pads: a line of the pads");
        tracing::info!(target: "build_core::pads::sys", "pads: a line of SDL3's");
        tracing::info!(target: "build_core::switch2", "switch2: a line of the Switch 2 Pro's driver");
        tracing::info!(target: "build_core::gamecube", "gamecube: a line of the GameCube adapter's driver");
        tracing::info!(target: "build_core::fsx", "fsx: a line of another part of build_core");
        drop(tee);
    }

    /// The builder's lines about the game's pads and the controllers its drivers read (`pads:`, `switch2:`,
    /// `gamecube:`, build_core's own) are in the game's `longshot_log.txt`, the log a player sends, with `--output
    /// json` (the Launcher's) too; build_core's other lines are not. Run: `mise run dev -- cargo test -p build-core
    /// --lib report::console`.
    #[test]
    fn the_pads_and_controller_lines_reach_the_games_log() {
        for json in [false, true] {
            let dir = std::env::temp_dir().join(format!("build-core-play-lines-{json}-{}", std::process::id()));
            let _ = std::fs::remove_dir_all(&dir);
            std::fs::create_dir_all(&dir).unwrap();
            let mut child = std::process::Command::new(std::env::current_exe().unwrap());
            child
                .args(["report::console::tests::play_lines_child", "--exact", "--ignored", "--nocapture"])
                .arg("--test-threads=1")
                .env(CHILD, &dir)
                .env_remove("BUILD_CORE_TEST_JSON");
            if json {
                child.env("BUILD_CORE_TEST_JSON", "1");
            }
            let out = child.output().unwrap();
            assert!(out.status.success(), "the child: {out:?}");
            let log = std::fs::read_to_string(dir.join(crate::game_log::NAME)).unwrap();
            // (the relay works: without JSON the program's own lines are on its standard error, so in the log)
            if !json {
                assert!(log.contains("the program's own line"), "the relay into the game's log: {log:?}");
            }
            for line in [
                "pads: a line of the pads",
                "pads: a line of SDL3's",
                "switch2: a line of the Switch 2 Pro's driver",
                "gamecube: a line of the GameCube adapter's driver",
            ] {
                assert!(log.contains(line), "{line:?} in the game's log (json {json}): {log:?}");
            }
            assert!(!log.contains("fsx:"), "build_core's other lines are not (json {json}): {log:?}");
            let _ = std::fs::remove_dir_all(&dir);
        }
    }
}
