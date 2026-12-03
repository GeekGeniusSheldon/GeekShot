//! Keep the game's standard output on the builder's JSON Lines stream. Its standard error is left as it is: the game's
//! log, which the builder copies into `longshot_log.txt` (`build_core::game_log`).
use serde_json::Value;
use std::{
    io::{self, BufRead, BufReader, Write},
    process::{Command, Stdio},
    thread::{self, JoinHandle},
    time::{Duration, Instant},
};

pub(super) struct Output(JoinHandle<()>);

impl Output {
    pub(super) fn attach(game: &mut Command) -> io::Result<Self> {
        let (stdout, out) = io::pipe()?;
        game.stdout(Stdio::from(out));
        Ok(Self(thread::Builder::new().spawn(move || relay(stdout))?))
    }

    pub(super) fn finish(self) {
        // An app opened by the game can inherit its output and outlive the game.
        let deadline = Instant::now() + Duration::from_millis(250);
        while !self.0.is_finished() && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(5));
        }
        if self.0.is_finished() {
            let _ = self.0.join();
        }
    }
}

fn startup_event(line: &[u8]) -> Option<Value> {
    let event = serde_json::from_slice::<Value>(line).ok()?;
    (event["v"] == build_core::report::VERSION
        && matches!(event["type"].as_str(), Some("startup_progress" | "game_ready")))
    .then_some(event)
}

fn relay(reader: io::PipeReader) {
    for line in BufReader::new(reader).split(b'\n').map_while(Result::ok) {
        if let Some(event) = startup_event(&line) {
            let _ = writeln!(io::stdout().lock(), "{event}");
        } else {
            crate::output::child_line("game", "stdout", &line);
        }
        // Keep draining even if the launcher disconnected, so the game can keep writing.
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn forwards_startup_events_and_wraps_other_game_output() {
        let ready = br#"{"v":1,"type":"startup_progress","stage":"pipelines","permille":50}"#;
        assert_eq!(startup_event(ready).unwrap()["permille"], 50);
        assert!(startup_event(b"a driver's message").is_none());
        assert!(startup_event(br#"{"v":1,"type":"done"}"#).is_none());
    }

    /// Which process of `the_games_stderr_reaches_its_log` this is, and the log's folder.
    const ROLE: &str = "LONGSHOT_TEST_JSON_OUTPUT_ROLE";
    const DIR: &str = "LONGSHOT_TEST_JSON_OUTPUT_DIR";
    const LINE: &str = "[hos host] a line of the game's";
    const READY: &str = r#"{"v":1,"type":"game_ready"}"#;

    /// This test run again as `role`.
    fn this_test_as(role: &str, dir: &std::path::Path) -> Command {
        let mut c = Command::new(std::env::current_exe().unwrap());
        c.args(["--exact", "--nocapture", "play::json_output::tests::the_games_stderr_reaches_its_log"])
            .env(ROLE, role)
            .env(DIR, dir);
        c
    }

    /// `play --output json`'s game: what it writes to its stderr is in the game's log, and its start-up events are on
    /// the builder's stdout. The builder is a process of its own, as it switches its stderr.
    #[test]
    fn the_games_stderr_reaches_its_log() {
        match std::env::var(ROLE).as_deref() {
            Ok("game") => {
                // (the test harness has begun a line of its own on stdout)
                writeln!(io::stdout(), "\n{READY}").unwrap();
                writeln!(io::stderr(), "{LINE}").unwrap();
                return;
            }
            Ok("builder") => {
                let dir = std::path::PathBuf::from(std::env::var_os(DIR).unwrap());
                let tails = dir.join("state");
                let (_, file) = build_core::game_log::open(&dir, &tails).unwrap();
                let tee = super::super::redacting_tee(Some(file), &tails, false).unwrap();
                let mut game = this_test_as("game", &dir);
                let output = Output::attach(&mut game).unwrap();
                let status = game.status().unwrap();
                drop(game);
                output.finish();
                drop(tee);
                assert!(status.success());
                return;
            }
            _ => {}
        }
        let dir = std::env::temp_dir().join(format!("longshot-json-output-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let out = this_test_as("builder", &dir).output().unwrap();
        let (stdout, stderr) = (String::from_utf8_lossy(&out.stdout), String::from_utf8_lossy(&out.stderr));
        assert!(out.status.success(), "{stdout}{stderr}");
        let log = std::fs::read_to_string(dir.join(build_core::game_log::NAME)).unwrap();
        let _ = std::fs::remove_dir_all(&dir);
        assert!(log.lines().any(|l| l == LINE), "the game's log has no line of the game's: {log:?}");
        assert!(stdout.lines().any(|l| l == READY), "{stdout}");
    }
}
