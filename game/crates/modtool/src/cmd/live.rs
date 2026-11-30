//! The commands that talk to the running game over its control bridge ([`crate::bridge`]): `status`, `log`,
//! `reload`, `restart`, `stop`, `eval`, `shot`, `press`, `stick`, `sequence`, `teleport`, `wait` and `raw`.
//!
//! Each takes `--socket ADDR` (default `HOS_CONTROL`, else the address `mod run` gives the game). A mod's id is the
//! one given, else the `mod.toml` of `--mod DIR`, else of the folder here. `--output json`'s result is the bridge's
//! reply (`status`: `{"status", "mods"}`); a refusal's code is the error's code.

use std::ffi::OsString;
use std::path::{Path, PathBuf};
use std::time::Duration;

use serde_json::{Value, json};

use crate::args::Args;
use crate::bridge::{self, Bridge};
use crate::cx::BuilderCx;
use crate::error::{Error, Result};
use crate::moddir::ModDir;
use crate::out::Out;

/// A request's own wait past the bridge's timeout: the reply's way back.
const SLACK: u64 = 5;
/// A request with nothing to wait for.
const SHORT: Duration = Duration::from_secs(10);

/// Which command.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum Cmd {
    Status,
    Log,
    Reload,
    Restart,
    Stop,
    Eval,
    Shot,
    Press,
    Stick,
    Sequence,
    Teleport,
    Wait,
    Raw,
}

/// The command a name is, if it is one of these.
#[must_use]
pub(crate) fn named(name: &str) -> Option<Cmd> {
    Some(match name {
        "status" => Cmd::Status,
        "log" => Cmd::Log,
        "reload" => Cmd::Reload,
        "restart" => Cmd::Restart,
        "stop" => Cmd::Stop,
        "eval" => Cmd::Eval,
        "shot" => Cmd::Shot,
        "press" => Cmd::Press,
        "stick" => Cmd::Stick,
        "sequence" => Cmd::Sequence,
        "teleport" => Cmd::Teleport,
        "wait" => Cmd::Wait,
        "raw" => Cmd::Raw,
        _ => return None,
    })
}

/// A whole number option, at least `lo`, else `default`.
fn number(a: &Args, cmd: &str, option: &str, default: u64, lo: u64) -> Result<u64> {
    match a.value(option) {
        None => Ok(default),
        Some(v) => v
            .parse::<u64>()
            .ok()
            .filter(|n| *n >= lo)
            .ok_or_else(|| Error::Usage(format!("mod {cmd}: {option}: a whole number, at least {lo}"))),
    }
}

/// The mod's id: `given`, else the `mod.toml` of `--mod DIR` (else of the folder here).
fn mod_id(given: Option<&str>, a: &Args) -> Result<String> {
    if let Some(id) = given {
        return Ok(id.to_owned());
    }
    let dir = Path::new(a.value("--mod").unwrap_or("."));
    let m = ModDir::open(dir).map_err(|_| {
        Error::Usage(format!(
            "no mod's id: give one (owner/name), or run this in a mod's folder (no mod.toml in {})",
            dir.display()
        ))
    })?;
    Ok(m.manifest()?.id.clone())
}

fn connect(a: &Args, cx: &BuilderCx<'_>) -> Result<Bridge> {
    Bridge::connect(&bridge::address(a.value("--socket"), cx))
}

/// Runs one of the commands.
pub(crate) fn run(cmd: Cmd, args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    match cmd {
        Cmd::Status => status(args, cx, out),
        Cmd::Log => log(args, cx, out),
        Cmd::Reload => {
            let a = Args::parse("reload", args, &[], &["--socket", "--mod"])?;
            let id = mod_id(a.at_most("reload", 1)?.first().map(String::as_str), &a)?;
            let r = connect(&a, cx)?.request("mod_reload", json!({ "mod": id }), SHORT)?;
            out.line(format!("{id}: reload asked for (the game makes it at its next frame; mod log shows it)"));
            out.result(r);
            Ok(())
        }
        Cmd::Restart => restart(args, cx, out),
        Cmd::Stop => {
            let a = Args::parse("stop", args, &[], &["--socket"])?;
            a.at_most("stop", 0)?;
            let r = connect(&a, cx)?.request("quit", json!({}), SHORT)?;
            out.line("the game closes");
            out.result(r);
            Ok(())
        }
        Cmd::Eval => eval(args, cx, out),
        Cmd::Shot => shot(args, cx, out),
        Cmd::Press | Cmd::Stick | Cmd::Sequence => input(cmd, args, cx, out),
        Cmd::Teleport => teleport(args, cx, out),
        Cmd::Wait => wait(args, cx, out),
        Cmd::Raw => raw(args, cx, out),
    }
}

fn status(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("status", args, &[], &["--socket"])?;
    a.at_most("status", 0)?;
    let mut b = connect(&a, cx)?;
    let s = b.request("status", json!({}), SHORT)?;
    out.line(format!(
        "game: {}, {} fps, {}{}",
        s["state"].as_str().unwrap_or("?"),
        s["fps"],
        s["version"].as_str().unwrap_or("?"),
        s["map"].as_str().map(|m| format!(", in {m}")).unwrap_or_default()
    ));
    let mods = match b.request("mods", json!({}), SHORT) {
        Ok(m) => Some(m),
        Err(e) => {
            out.line(format!("mods: not listed ({e})"));
            None
        }
    };
    if let Some(m) = &mods {
        if m["dev"] == true {
            out.line("dev mode: on");
        }
        for x in m["mods"].as_array().into_iter().flatten() {
            let mut line = format!("  {:<32} {}", x["id"].as_str().unwrap_or("?"), x["state"].as_str().unwrap_or("?"));
            if let Some(f) = x["faults"].as_u64().filter(|f| *f > 0) {
                line.push_str(&format!(", {f} faults"));
            }
            if let Some(why) = x["why"].as_str().filter(|w| !w.is_empty()) {
                line.push_str(&format!(": {why}"));
            }
            if let Some(last) = x["lastFault"].as_str().filter(|w| !w.is_empty()) {
                line.push_str(&format!("\n    last fault: {last}"));
            }
            out.line(line);
        }
        if let Some(p) = m["prompt"].as_object() {
            out.line(format!(
                "waiting: the player's answer to {}'s question ({}), in the game",
                p.get("mod").and_then(Value::as_str).unwrap_or("?"),
                p.get("kind").and_then(Value::as_str).unwrap_or("?")
            ));
        }
    }
    out.result(json!({ "status": s, "mods": mods }));
    Ok(())
}

/// A mod's log line as printed.
fn log_line(l: &Value) -> String {
    format!("{:<5} {}", l["level"].as_str().unwrap_or(""), l["text"].as_str().unwrap_or(""))
}

/// The lines of `now` not in `before`: past the longest end of `before` that `now` starts with (the game keeps the
/// last lines alone, with no numbers).
fn new_lines<'a>(before: &[Value], now: &'a [Value]) -> &'a [Value] {
    let most = before.len().min(now.len());
    let kept = (0..=most).rev().find(|&k| before[before.len() - k..] == now[..k]).unwrap_or(0);
    &now[kept..]
}

fn log(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("log", args, &["--follow"], &["--socket", "--mod", "--lines", "--every"])?;
    let id = mod_id(a.at_most("log", 1)?.first().map(String::as_str), &a)?;
    let lines = number(&a, "log", "--lines", 50, 0)?;
    let every = Duration::from_millis(number(&a, "log", "--every", 500, 10)?);
    let mut b = connect(&a, cx)?;
    let r = b.request("mod_logs", json!({ "mod": id, "lines": lines }), SHORT)?;
    let mut seen: Vec<Value> = r["lines"].as_array().cloned().unwrap_or_default();
    for l in &seen {
        out.line(log_line(l));
    }
    if !a.has("--follow") {
        out.result(r);
        return Ok(());
    }
    // (the game sends no mod log events: its last lines are asked for again, and what is new printed)
    loop {
        std::thread::sleep(every);
        let r = match b.request("mod_logs", json!({ "mod": id, "lines": 200 }), SHORT) {
            Ok(r) => r,
            Err(Error::Op(e)) if e.code == "closed" => {
                out.line("(the game closed)");
                return Ok(());
            }
            Err(e) => return Err(e),
        };
        let now = r["lines"].as_array().cloned().unwrap_or_default();
        for l in new_lines(&seen, &now) {
            out.line(log_line(l));
        }
        seen = now;
    }
}

fn restart(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("restart", args, &["--manifest"], &["--socket", "--mod", "--timeout"])?;
    let timeout = number(&a, "restart", "--timeout", 30, 1)?;
    let mut b = connect(&a, cx)?;
    if a.has("--manifest") {
        a.at_most("restart", 0)?;
        let r = b.request("relaunch", json!({}), SHORT)?;
        out.line("the game starts again, to read mod.toml (mod status answers once it is up)");
        out.result(r);
        return Ok(());
    }
    let id = mod_id(a.at_most("restart", 1)?.first().map(String::as_str), &a)?;
    let r = b.job("mod_restart", json!({ "mod": id }), Duration::from_secs(timeout), Duration::from_millis(100))?;
    out.line(if r["state"] == "waiting" || r["prompt"].is_string() {
        format!("{id}: started again; it waits for the player's answer to its permissions, in the game")
    } else {
        format!("{id}: started again from its entry: it runs")
    });
    out.result(r);
    Ok(())
}

fn eval(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("eval", args, &[], &["--socket", "--mod", "--id", "-f", "--timeout"])?;
    let timeout = number(&a, "eval", "--timeout", 30, 1)?;
    let code = match a.value("-f") {
        Some(_) if !a.plain.is_empty() => return Err(Error::Usage("mod eval: the code or -f FILE, not both".into())),
        Some(f) => std::fs::read_to_string(f).map_err(|e| Error::io(f, e))?,
        None => a.plain.join(" "),
    };
    if code.trim().is_empty() {
        return Err(Error::Usage("mod eval: the code (export default 1 + 1), or -f FILE".into()));
    }
    let id = mod_id(a.value("--id"), &a)?;
    let mut b = connect(&a, cx)?;
    let r =
        b.job("mod_eval", json!({ "mod": id, "code": code }), Duration::from_secs(timeout), Duration::from_millis(50))?;
    for l in r["lines"].as_array().into_iter().flatten() {
        out.line(format!("log {}", log_line(l)));
    }
    if let Some(n) = r["linesCut"].as_u64().filter(|n| *n > 0) {
        out.line(format!("log ({n} more lines not kept)"));
    }
    let failed = r["error"].is_object();
    if failed {
        out.line(format!("error: {}", r["error"]["message"].as_str().unwrap_or("?")));
        if let Some(stack) = r["error"]["stack"].as_str().filter(|s| !s.is_empty()) {
            out.line(stack.lines().map(|l| format!("  {l}")).collect::<Vec<_>>().join("\n"));
        }
    } else {
        out.line(serde_json::to_string_pretty(&r["value"]).unwrap_or_default());
    }
    let message = r["error"]["message"].as_str().unwrap_or_default().to_owned();
    out.result(r);
    if failed { Err(Error::Failed(format!("the eval threw: {message}"))) } else { Ok(()) }
}

fn shot(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("shot", args, &[], &["--socket", "--timeout"])?;
    let timeout = number(&a, "shot", "--timeout", 30, 1)?;
    let want = a.at_most("shot", 1)?.first().map(|p| std::path::absolute(p).unwrap_or_else(|_| PathBuf::from(p)));
    let mut b = connect(&a, cx)?;
    // (a path of our own: the game writes it in the socket's folder, the one it may write while confined, under a
    //  name of ours, and it is moved here; with none, the bridge's shots/ folder)
    let mut req = json!({ "timeout": timeout });
    if want.is_some() {
        let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_nanos());
        req["path"] = json!(format!("shots/modtool-{}-{now}.png", std::process::id()));
    }
    let mut r = b.request("shot", req, Duration::from_secs(timeout + SLACK))?;
    if let Some(to) = &want {
        let from = PathBuf::from(r["path"].as_str().unwrap_or_default());
        // (read through no link: the file the game wrote, a plain one)
        let meta = std::fs::symlink_metadata(&from).map_err(|e| Error::io(&from, e))?;
        if !meta.is_file() {
            return Err(Error::Failed(format!("{}: not a plain file: not taken", from.display())));
        }
        if std::fs::rename(&from, to).is_err() {
            std::fs::copy(&from, to).map_err(|e| Error::io(to, e))?;
            let _ = std::fs::remove_file(&from);
        }
        r["game_path"] = r["path"].take();
        r["path"] = json!(to.display().to_string());
    }
    out.line(format!(
        "{}{}, present {}",
        r["path"].as_str().unwrap_or("?"),
        r["width"].as_u64().map(|w| format!(" ({w}x{})", r["height"])).unwrap_or_default(),
        r["present"]
    ));
    out.result(r);
    Ok(())
}

fn input(cmd: Cmd, args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let (name, valued): (&str, &[&'static str]) = match cmd {
        Cmd::Sequence => ("sequence", &["--socket", "--units"]),
        Cmd::Stick => ("stick", &["--socket", "--frames"]),
        _ => ("press", &["--socket", "--frames"]),
    };
    let a = Args::parse(name, args, &["--exclusive"], valued)?;
    let frames = number(&a, name, "--frames", 8, 1)?;
    let (mut req, longest) = match cmd {
        Cmd::Press => match a.plain.as_slice() {
            [buttons] => (json!({ "buttons": buttons, "frames": frames }), frames),
            _ => {
                return Err(Error::Usage(
                    "mod press <BUTTONS>: \"A\" or \"A+B\" (A B X Y L R ZL ZR PLUS MINUS LS RS UP DOWN LEFT RIGHT, \
                     LUP LDOWN LLEFT LRIGHT, RUP ...)"
                        .into(),
                ));
            }
        },
        Cmd::Stick => {
            let usage = || Error::Usage("mod stick <L|R> <X> <Y>: x and y from -1 to 1 (stick L 0 1: forward)".into());
            let [which, x, y] = a.plain.as_slice() else { return Err(usage()) };
            let which = which.to_ascii_uppercase();
            let (Ok(x), Ok(y)) = (x.parse::<f64>(), y.parse::<f64>()) else { return Err(usage()) };
            if !(which == "L" || which == "R") || !(-1.0..=1.0).contains(&x) || !(-1.0..=1.0).contains(&y) {
                return Err(usage());
            }
            (json!({ "stick": which, "x": x, "y": y, "frames": frames }), frames)
        }
        _ => {
            let [file] = a.plain.as_slice() else {
                return Err(Error::Usage("mod sequence <FILE>: JSON steps, or HOS_INPUT_SCRIPT's text".into()));
            };
            let text = std::fs::read_to_string(file).map_err(|e| Error::io(file, e))?;
            sequence(&text)?
        }
    };
    if let Some(u) = a.value("--units") {
        req["units"] = json!(u);
    }
    if a.has("--exclusive") {
        req["exclusive"] = json!(true);
    }
    // (the bridge's own default: 30 s plus the frames at 10 fps)
    let wait = Duration::from_secs(30 + longest / 10 + SLACK);
    let r = connect(&a, cx)?.request(name, req, wait)?;
    out.line(format!("{name}: frames {} to {}", r["start"], r["end"]));
    out.result(r);
    Ok(())
}

/// A sequence file's request: JSON steps (a list, or `{"steps": [...]}`), else `HOS_INPUT_SCRIPT`'s text; and its
/// frames, at least 600.
fn sequence(text: &str) -> Result<(Value, u64)> {
    let steps = match serde_json::from_str::<Value>(text) {
        Ok(Value::Array(s)) => s,
        Ok(Value::Object(mut o)) => match o.remove("steps") {
            Some(Value::Array(s)) => s,
            _ => return Err(Error::Usage("mod sequence: JSON is a list of steps, or {\"steps\": [...]}".into())),
        },
        Ok(_) => return Err(Error::Usage("mod sequence: JSON is a list of steps, or {\"steps\": [...]}".into())),
        Err(_) => return Ok((json!({ "script": text.trim() }), 600)),
    };
    let longest = steps
        .iter()
        .map(|s| s["at"].as_u64().unwrap_or(0).saturating_add(s["frames"].as_u64().unwrap_or(8)))
        .fold(600, u64::max);
    Ok((json!({ "steps": steps }), longest))
}

fn teleport(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("teleport", args, &[], &["--socket", "--timeout"])?;
    let timeout = number(&a, "teleport", "--timeout", 10, 1)?;
    let req = match a.at_most("teleport", 1)?.first() {
        None => json!({}),
        Some(to) => match to.parse::<u64>() {
            Ok(n) => json!({ "to": n, "timeout": timeout }),
            Err(_) => json!({ "to": to, "timeout": timeout }),
        },
    };
    let r = connect(&a, cx)?.request("teleport", req, Duration::from_secs(timeout + SLACK))?;
    if let Some(ds) = r["destinations"].as_array() {
        for d in ds {
            out.line(format!(
                "{:>3}  {}  {}",
                d["index"].as_u64().map_or_else(|| "?".to_owned(), |i| i.to_string()),
                d["child"].as_str().unwrap_or("-"),
                d["adult"].as_str().unwrap_or("-")
            ));
        }
    } else {
        out.line(format!(
            "teleport: {}{}",
            if r["sent"] == false { "not sent" } else { "sent" },
            r["map"].as_str().map(|m| format!(" to {m}")).unwrap_or_default()
        ));
    }
    out.result(r);
    Ok(())
}

/// The game's states `wait` takes by name.
const STATES: [&str; 5] = ["boot", "intro", "menu", "loading", "play"];

fn wait(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("wait", args, &[], &["--socket", "--timeout"])?;
    let timeout = number(&a, "wait", "--timeout", 60, 0)?;
    let usage = || {
        Error::Usage(format!(
            "mod wait: a state ({}) or an event (in_play, loading_start, loading_end, change, map [NAME], frames N)",
            STATES.join(", ")
        ))
    };
    let plain: Vec<&str> = a.plain.iter().map(String::as_str).collect();
    let mut req = match plain.as_slice() {
        [s] if STATES.contains(s) => json!({ "event": "state", "state": s }),
        [e @ ("in_play" | "loading_start" | "loading_end" | "change")] => json!({ "event": e }),
        ["map"] => json!({ "event": "map" }),
        ["map", m] => json!({ "event": "map", "map": m }),
        ["frames", n] => json!({ "event": "present", "frames": n.parse::<u64>().map_err(|_| usage())? }),
        _ => return Err(usage()),
    };
    req["timeout"] = json!(timeout);
    let r = connect(&a, cx)?.request("wait", req, Duration::from_secs(timeout + SLACK))?;
    out.line(format!("{}: at frame {}", plain[0], r["frame"]));
    out.result(r);
    Ok(())
}

fn raw(args: &[OsString], cx: &BuilderCx<'_>, out: &mut Out) -> Result<()> {
    let a = Args::parse("raw", args, &[], &["--socket", "--timeout"])?;
    let [text] = a.plain.as_slice() else {
        return Err(Error::Usage("mod raw: one request, as JSON ('{\"cmd\": \"status\"}')".into()));
    };
    let req: Value = serde_json::from_str(text).map_err(|e| Error::Usage(format!("mod raw: not JSON: {e}")))?;
    let Some(mut req) = req.as_object().cloned().filter(|o| o.get("cmd").is_some_and(Value::is_string)) else {
        return Err(Error::Usage("mod raw: an object with \"cmd\"".into()));
    };
    let cmd = req.remove("cmd").and_then(|c| c.as_str().map(str::to_owned)).unwrap_or_default();
    req.remove("id");
    let own = req.get("timeout").and_then(Value::as_u64).map_or(60, |t| t + SLACK);
    let timeout = number(&a, "raw", "--timeout", own, 1)?;
    let r = connect(&a, cx)?.request(&cmd, Value::Object(req), Duration::from_secs(timeout))?;
    out.line(serde_json::to_string_pretty(&r).unwrap_or_default());
    out.result(r);
    Ok(())
}

#[cfg(all(test, unix))]
mod tests {
    use serde_json::{Value, json};

    use super::new_lines;
    use crate::bridge::fake::{FakeBridge, ok, refused};
    use crate::cx::OutputMode;
    use crate::testing::{FakeBuilder, Scratch};

    /// A fake game: status, mods, logs, jobs, inputs, shots (written into `dir`), teleports, waits, quit.
    fn game(dir: &std::path::Path) -> FakeBridge {
        let shots = dir.to_path_buf();
        FakeBridge::serve(
            dir,
            Box::new(move |req| {
                let r = match req["cmd"].as_str().unwrap_or("") {
                    "status" => ok(req, json!({"state": "play", "fps": 60.0, "version": "v9", "map": "Kokiri"})),
                    "mods" => ok(
                        req,
                        json!({"dev": true, "prompt": null, "mods": [
                            {"id": "me/hud", "state": "running", "faults": 2, "why": "", "lastFault": "boom"}]}),
                    ),
                    "mod_logs" if req["mod"] == "me/hud" => {
                        ok(req, json!({"mod": "me/hud", "lines": [{"level": "info", "text": "hello"}]}))
                    }
                    "mod_logs" => refused(req, "refused", "no mod x/y in this game"),
                    "mod_reload" => ok(req, json!({})),
                    "mod_eval" | "mod_restart" => ok(req, json!({"ticket": 3})),
                    "mod_job" => ok(
                        req,
                        json!({"state": "done", "mod": "me/hud", "value": {"a": 1},
                               "lines": [{"level": "info", "text": "in eval"}], "linesCut": 0, "error": null}),
                    ),
                    "press" | "stick" | "sequence" => ok(req, json!({"start": 10, "end": 18})),
                    "shot" => {
                        let p = shots.join(req["path"].as_str().unwrap_or("shots/default.png"));
                        std::fs::create_dir_all(p.parent().expect("parent")).expect("shots");
                        std::fs::write(&p, b"\x89PNG").expect("shot");
                        ok(req, json!({"path": p.display().to_string(), "width": 1280, "height": 720, "present": 5}))
                    }
                    "teleport" if req.get("to").is_none() => {
                        ok(req, json!({"destinations": [{"index": 0, "child": "A", "adult": null}]}))
                    }
                    "teleport" => ok(req, json!({"sent": true, "map": "B"})),
                    "wait" => ok(req, json!({"state": "play", "waited": 3})),
                    "quit" => ok(req, json!({"quitting": true})),
                    _ => refused(req, "unknown_cmd", "no command"),
                };
                Some(vec![r])
            }),
        )
    }

    fn run(b: &FakeBuilder, fake: &FakeBridge, args: &[&str]) -> (crate::error::Result<()>, String) {
        let mut all: Vec<&str> = args.to_vec();
        let sock = fake.arg();
        all.extend(["--socket", &sock]);
        b.run(&all)
    }

    #[test]
    fn status_lists_the_game_and_its_mods() {
        let s = Scratch::new("live-status");
        let fake = game(s.path());
        let b = FakeBuilder::new("live-status");
        let (r, text) = run(&b, &fake, &["status"]);
        assert!(r.is_ok(), "{text}");
        assert!(text.contains("game: play, 60.0 fps, v9, in Kokiri"), "{text}");
        assert!(text.contains("me/hud") && text.contains("2 faults") && text.contains("last fault: boom"), "{text}");
        assert_eq!(fake.cmds(), ["status", "mods"]);
    }

    #[test]
    fn log_reload_and_restart_name_the_mod() {
        let s = Scratch::new("live-mod");
        s.write(
            "mod/mod.toml",
            crate::testing::toml_of(
                r#"{"id": "me/hud", "name": "Hud", "version": "1.0.0", "license": "MIT", "api": "0.1",
                "runtime": "js", "entry": "src/main.ts", "game": {"builds": ["*"]}, "permissions": []}"#,
            ),
        );
        let fake = game(s.path());
        let b = FakeBuilder::new("live-mod");
        let dir = s.path().join("mod").to_string_lossy().into_owned();
        let (r, text) = run(&b, &fake, &["log", "--mod", &dir, "--lines", "5"]);
        assert!(r.is_ok(), "{text}");
        assert!(text.contains("info  hello"), "{text}");
        assert_eq!(fake.requests()[0]["lines"], 5);
        let (r, _) = run(&b, &fake, &["reload", "me/hud"]);
        assert!(r.is_ok());
        let (r, text) = run(&b, &fake, &["restart", "me/hud"]);
        assert!(r.is_ok(), "{text}");
        assert!(text.contains("started again"), "{text}");
        let (r, text) = run(&b, &fake, &["log", "x/y"]);
        assert!(matches!(&r, Err(crate::Error::Op(e)) if e.code == "refused"), "{text}");
        let ids: Vec<Value> = fake.requests().iter().map(|q| q["mod"].clone()).collect();
        assert_eq!(ids[1], "me/hud");
        assert_eq!(fake.cmds(), ["mod_logs", "mod_reload", "mod_restart", "mod_job", "mod_logs"]);
    }

    #[test]
    fn eval_prints_the_value_and_the_lines() {
        let s = Scratch::new("live-eval");
        let fake = game(s.path());
        let mut b = FakeBuilder::new("live-eval");
        let (r, text) = run(&b, &fake, &["eval", "--id", "me/hud", "export default {a: 1}"]);
        assert!(r.is_ok(), "{text}");
        assert!(text.contains("log info  in eval") && text.contains("\"a\": 1"), "{text}");
        assert_eq!(fake.requests()[0]["code"], "export default {a: 1}");
        b.output = OutputMode::Json;
        let (r, text) = run(&b, &fake, &["eval", "--id", "me/hud", "1"]);
        assert!(r.is_ok());
        let doc: Value = serde_json::from_str(text.trim()).expect("one document");
        assert_eq!(doc["result"]["value"]["a"], 1);
        let (r, _) = run(&b, &fake, &["eval", "--id", "me/hud"]);
        assert!(matches!(r, Err(crate::Error::Usage(_))));
    }

    #[test]
    fn inputs_teleport_wait_and_stop() {
        let s = Scratch::new("live-input");
        let fake = game(s.path());
        let b = FakeBuilder::new("live-input");
        assert!(run(&b, &fake, &["press", "A+B", "--frames", "4", "--exclusive"]).0.is_ok());
        assert!(run(&b, &fake, &["stick", "l", "-0.5", "1"]).0.is_ok());
        let seq = s.write("seq.txt", "0:A,30:B/12\n");
        assert!(run(&b, &fake, &["sequence", &seq.to_string_lossy(), "--units", "hos"]).0.is_ok());
        let (r, text) = run(&b, &fake, &["teleport"]);
        assert!(r.is_ok() && text.contains("  0  A  -"), "{text}");
        assert!(run(&b, &fake, &["teleport", "3"]).0.is_ok());
        assert!(run(&b, &fake, &["wait", "map", "Kokiri", "--timeout", "2"]).0.is_ok());
        assert!(run(&b, &fake, &["wait", "frames", "3"]).0.is_ok());
        assert!(matches!(run(&b, &fake, &["wait", "nope"]).0, Err(crate::Error::Usage(_))));
        assert!(matches!(run(&b, &fake, &["stick", "L", "2", "0"]).0, Err(crate::Error::Usage(_))));
        assert!(run(&b, &fake, &["stop"]).0.is_ok());
        let q = fake.requests();
        assert_eq!(q[0], json!({"id": 1, "cmd": "press", "buttons": "A+B", "frames": 4, "exclusive": true}));
        assert_eq!((q[1]["stick"].clone(), q[1]["x"].clone()), (json!("L"), json!(-0.5)));
        assert_eq!((q[2]["script"].clone(), q[2]["units"].clone()), (json!("0:A,30:B/12"), json!("hos")));
        assert_eq!(q[4]["to"], 3);
        assert_eq!(
            (q[5]["event"].clone(), q[5]["map"].clone(), q[5]["timeout"].clone()),
            (json!("map"), json!("Kokiri"), json!(2))
        );
        assert_eq!((q[6]["event"].clone(), q[6]["frames"].clone()), (json!("present"), json!(3)));
        assert_eq!(fake.cmds().last().map(String::as_str), Some("quit"));
    }

    #[test]
    fn a_shot_is_moved_where_asked() {
        let s = Scratch::new("live-shot");
        let fake = game(s.path());
        let b = FakeBuilder::new("live-shot");
        let to = s.path().join("mine.png");
        let (r, text) = run(&b, &fake, &["shot", &to.to_string_lossy()]);
        assert!(r.is_ok(), "{text}");
        assert_eq!(std::fs::read(&to).expect("moved"), b"\x89PNG");
        let asked = fake.requests()[0]["path"].as_str().expect("a path of ours").to_owned();
        assert!(asked.starts_with("shots/modtool-"), "{asked}");
        assert!(!s.path().join(&asked).exists());
        assert!(text.contains("(1280x720)"), "{text}");
    }

    #[test]
    fn raw_sends_the_request_as_given() {
        let s = Scratch::new("live-raw");
        let fake = game(s.path());
        let b = FakeBuilder::new("live-raw");
        let (r, text) = run(&b, &fake, &["raw", r#"{"cmd": "teleport", "id": 50, "to": "B"}"#]);
        assert!(r.is_ok(), "{text}");
        assert_eq!(fake.requests()[0], json!({"id": 1, "cmd": "teleport", "to": "B"}));
        assert!(matches!(run(&b, &fake, &["raw", "[1]"]).0, Err(crate::Error::Usage(_))));
        let (r, _) = run(&b, &fake, &["raw", r#"{"cmd": "nope"}"#]);
        assert!(matches!(&r, Err(crate::Error::Op(e)) if e.code == "unknown_cmd"));
    }

    #[test]
    fn no_game_is_said() {
        let s = Scratch::new("live-none");
        let b = FakeBuilder::new("live-none");
        let none = s.path().join("none.sock").to_string_lossy().into_owned();
        let (r, _) = b.run(&["status", "--socket", &none]);
        assert!(matches!(&r, Err(crate::Error::Op(e)) if e.code == "no_game"));
    }

    #[test]
    fn follow_prints_only_new_lines() {
        let l = |t: &str| json!({"level": "info", "text": t});
        let before = [l("a"), l("b"), l("c")];
        assert_eq!(new_lines(&before, &[l("b"), l("c"), l("d")]), [l("d")]);
        assert_eq!(new_lines(&before, &[l("a"), l("b"), l("c")]), [] as [Value; 0]);
        assert_eq!(new_lines(&[], &[l("x")]), [l("x")]);
        assert_eq!(new_lines(&before, &[l("x"), l("y")]), [l("x"), l("y")]);
    }
}
